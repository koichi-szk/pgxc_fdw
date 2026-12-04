/*
 *============================================================================
 *
 * Main pgxc_fdw source:
 *
 * _PG_init()
 *
 *============================================================================
 */

#include <string.h>
#include "postgres.h"

#include "fmgr.h"

#include "access/reloptions.h"
#include "catalog/pg_foreign_data_wrapper.h"
#include "catalog/pg_foreign_server.h"
#include "catalog/pg_user_mapping.h"
#include "catalog/pg_foreign_table.h"
#include "catalog/pg_attribute.h"
#include "catalog/pg_user_mapping.h"
#include "commands/defrem.h"
#include "commands/extension.h"
#include "common/ip.h"
#include "foreign/foreign.h"
#include "libpq/auth.h"
#include "libpq/libpq-be.h"
#include "miscadmin.h"
#include "nodes/pg_list.h"
#include "storage/ipc.h"
#include "storage/lwlock.h"
#include "storage/shmem.h"
#include "utils/acl.h"
#include "utils/builtins.h"
#include "utils/elog.h"
#include "utils/guc.h"
#include "utils/memutils.h"
#include "utils/varlena.h"

#include "pgxc_fdw.h"
#include "pgxc_fdw_guc.h"

PG_MODULE_MAGIC;

#define PgxcFdwName	"pgxc_fdw"

void	_PG_init(void);
void	_PG_fini(void);
static void register_workers(void);
static bool existsNode(char *node_name);

/* Transaction callbacks */
static void pgxc_dfw_xact_callback(XactEvent event, void *arg);
static void pgxc_dfw_subxact_callback(SubXactEvent event,
		SubTransactionId mySubid, SubTransactionId parentSubid, void *arg);
static void	pgxc_clean_conn(bool can_issue_error);

static pgxcShmem *pgxc_shmem;

inline size_t pgxc_fdw_shmSize(void)
{
	size_t	shmSize;

	shmSize = MAXALIGN(sizeof(pgxcShmem)) +
			  (MAXALIGN(sizeof(pgxcPgproc)) * pgxc_max_transactions) +
			  (MAXALIGN(sizeof(pgxcRemoteWaiting)) * pgxc_max_remote_conn);
	return shmSize;

}

/* Shared memory size request and allocation */

static shmem_request_hook_type prev_shmem_request_hook = NULL;
static shmem_startup_hook_type prev_shmem_startup_hook = NULL;


static void
pgxc_shmem_request(void)
{
    if (prev_shmem_request_hook)
        prev_shmem_request_hook();

    /* Reserve shared memory */
    RequestAddinShmemSpace(pgxc_fdw_shmSize());
    
    /* Reserve LWLock tranche */
    RequestNamedLWLockTranche("pgxc_fdw_tranche", 1);
}

static void
pgxc_shmem_startup(void)
{
    bool found;

    if (prev_shmem_startup_hook)
        prev_shmem_startup_hook();

    /* Acquire LWLock for Shmem initialization */
    LWLockAcquire(AddinShmemInitLock, LW_EXCLUSIVE);

    /* Allocate shared memory */
    pgxc_shmem = ShmemInitStruct("pgxc_fdw_shmem",
                               pgxc_fdw_shmSize(),
                               &found);

    if (!found)
    {
		/* Initialize shmem contents */
		pgxcPgproc			*curr_pgproc;
		pgxcRemoteWaiting	*curr_conn;
		int	ii;

        memset(pgxc_shmem, 0, pgxc_fdw_shmSize());
        pgxc_shmem->lock = &(GetNamedLWLockTranche("pgxc_fdw_tranche"))->lock;
        pgxc_shmem->num_pgxcPgproc = pgxc_max_transactions;
		pgxc_shmem->num_pgxcRemoteWaiting = pgxc_max_remote_conn;
		pgxc_shmem->pgxc_pgproc
			= (pgxcPgproc *)((char *)pgxc_shmem + (MAXALIGN(sizeof(pgxcPgproc))));
		pgxc_shmem->pgxc_remoteWait
				= (pgxcRemoteWaiting *)((char *)(pgxc_shmem->pgxc_pgproc)
						+ MAXALIGN(sizeof(pgxcPgproc)) * pgxc_max_remote_conn);
		/* Initialilze pgxc_pgproc */
		for (curr_pgproc = pgxc_shmem->pgxc_pgproc, ii = 0;
				ii < pgxc_max_transactions;
				ii++, curr_pgproc++)
		{
			if (ii  == 0)
				curr_pgproc->prev = NULL;
			else
				curr_pgproc->prev = &(pgxc_shmem->pgxc_pgproc)[ii-1];
			if (ii == (pgxc_max_transactions - 1))
				curr_pgproc->next = NULL;
			else
				curr_pgproc->next = &(pgxc_shmem->pgxc_pgproc)[ii+1];
		}
		pgxcProcPool = pgxc_shmem->pgxc_pgproc;
		pgxcProcInUse = NULL;
		for (curr_conn = pgxc_shmem->pgxc_remoteWait, ii = 0;
				ii < pgxc_max_remote_conn;
				ii++, curr_conn++)
		{
			if (ii == 0)
				curr_conn->prev = NULL;
			else
				curr_conn->prev = &(pgxc_shmem->pgxc_remoteWait)[ii-1];
			if (ii == (pgxc_max_remote_conn - 1))
				curr_conn->next = NULL;
			else
				curr_conn->next = &(pgxc_shmem->pgxc_remoteWait)[ii+1];
		}
		pgxcRemoteWaitPool = pgxc_shmem->pgxc_remoteWait;
		pgxcRemoteWaitInUse = NULL;
	}
    LWLockRelease(AddinShmemInitLock);
}



/* My backend information */
pgxcPgproc *MyPgxcPgproc;

/* Client ahtnentication hook */
/* Prev value */
static ClientAuthentication_hook_type prev_ClientAuthentication_hook = NULL;

/* My hook */
static void pgxc_client_auth_hook(Port *port, int status);

/* Hook at the end of the session */
static void pgxc_backend_exit_callback(int code, Datum arg);

/* Hook itself */

void
_PG_init(void)
{
    elog(LOG, "pgxc_fdw: _PG_init() called");

	/* Setting up PGXC_FDW specific GUCs */
	pgxc_set_guc();

	/* Set shared memory request and init */

	prev_shmem_request_hook = shmem_request_hook;
    shmem_request_hook = pgxc_shmem_request;

    prev_shmem_startup_hook = shmem_startup_hook;
    shmem_startup_hook = pgxc_shmem_startup;

	/* Register worker processes */

	register_workers();

	/* Client authentication hook -- This is called when the backend starts and authentication completed. */

	prev_ClientAuthentication_hook = ClientAuthentication_hook;
    ClientAuthentication_hook = pgxc_client_auth_hook;

	/* Register transaction callbacks */

	RegisterXactCallback(pgxc_dfw_xact_callback, NULL);
	RegisterSubXactCallback(pgxc_dfw_subxact_callback, NULL);
}

pgxcPgproc *assignPgxcPgproc(void)
{
	pgxcPgproc *rv = NULL;

    LWLockAcquire(pgxc_shmem->lock, LW_EXCLUSIVE);
	if (pgxcProcPool)
	{
		rv = pgxcProcPool;
		pgxcProcPool = rv->next;
		rv->next = pgxcProcInUse->next;
		pgxcProcInUse->prev = rv;
		rv->prev = NULL;
		rv->myPid = getpid();
		rv->backend_type = PGXC_FDW_UNDEF;
		rv->remoteBlocker = NULL;
	}
    LWLockRelease(pgxc_shmem->lock);

	return rv;
}

void returnPgxcPgproc(pgxcPgproc *pgxc_pgproc)
{
	if (pgxc_pgproc == NULL)
		return;

    LWLockAcquire(pgxc_shmem->lock, LW_EXCLUSIVE);

	if (pgxc_pgproc->next == NULL)
	{
		if (pgxc_pgproc->prev == NULL)
		{
			pgxcProcInUse = NULL;
		}
		else
		{
			pgxc_pgproc->prev->next = pgxc_pgproc->next;
		}
	}
	else
	{
		pgxc_pgproc->next->prev = pgxc_pgproc->prev;
		pgxcProcInUse = pgxc_pgproc->next;
	}
	pgxc_pgproc->prev = NULL;
	pgxc_pgproc->next = pgxcProcPool;
	pgxcProcPool = pgxc_pgproc;

    LWLockRelease(pgxc_shmem->lock);
}


/* Client authentication hook */
static void pgxc_client_auth_hook(Port *port, int status)
{
	if (prev_ClientAuthentication_hook)
        prev_ClientAuthentication_hook(port, status);

	if (status != STATUS_OK)
		return;
	/* Register the callback at the end of the backend */
	before_shmem_exit(pgxc_backend_exit_callback, (Datum) 0);

	/* initialize PGXC_PGPROC for this backend */
	MyPgxcPgproc = NULL;

	/* PGXC backend initialize */
	/*
	 * If Application name is not pgxc_fdw.pgxc_app_name, then do nothing.  The backend is
	 * pure user application backend or other worker.
	 */
	if (application_name)
	{
		int	ret;
		char Remote_host[NI_MAXHOST];
		char *remote_host;
		char Remote_port[NI_MAXSERV];
		char *remote_port;

		/*
		 * Because this is called just after the backend authenticatino, we assume
		 * application name from the client is not changed and use authentication
		 * information passed from the caller.
		 */
		if (strcmp(port->application_name, pgxc_app_name) == 0)
		{
			MyPgxcPgproc = assignPgxcPgproc();
			if (MyPgxcPgproc == NULL)
				elog(FATAL,
						"No more pgxcPgproc available. "
						"Increate pgxc.maxtransactions and restart the database.");
			MyPgxcPgproc->backend_type = PGXC_FDW_CHILD;
			MyPgxcPgproc->remoteBlocker = NULL;
			elog(LOG,
					"The backend %d is pgxc_fdw child backend. "
					"Initialized pgxc_fdw backend information.", MyPgxcPgproc->myPid);
			if ((client_min_messages <= DEBUG1) || (log_min_messages[MyBackendType] <= DEBUG1))
			{
				/* For DEBUG1 or more detailed log_min_messages or client_min_messages */
				ret = pg_getnameinfo_all(&port->raddr.addr,
						port->raddr.salen,
						Remote_host, sizeof(Remote_host),
						Remote_port, sizeof(Remote_port),
						NI_NUMERICHOST | NI_NUMERICSERV);
				remote_host = (ret == 0)? Remote_host : "none";
				remote_port = (ret == 0)? Remote_port : "none";
				elog(DEBUG1, "Pgxc_child backend. "
						"Dbname: \"%s\", username: \"%s\", application_name: \"%s\", "
						"pg_hba: \"%s\", client host: \"%s\", client port: \"%s\"",
						port->database_name ? port->database_name : "none",
						port->user_name ? port->user_name : "none",
						port->application_name,
						port->hba ? port->hba->rawline : "none", 
						remote_host, remote_port);
			}
		}
	}
}

static void pgxc_backend_exit_callback(int code, Datum arg)
{
	/* Need to return pgxcPgproc */
	if (MyPgxcPgproc)
		returnPgxcPgproc(MyPgxcPgproc);
	MyPgxcPgproc = NULL;
}


/*
 * Register worker processes:
 *
 *	HLC generator,
 *	Distributed deadlock detector:
 */
static void register_workers(void)
{
}


void
_PG_fini(void)
{
    elog(LOG, "pgxc_fdw: _PG_fini() called");
}


/*
 * Validators
 */

/* Server validator */

/*
 * pgxc_fdw server has the following properties:
 *
 *`is_cluster: true/false.  Default is false.   If cluster is true, this server represents all the pgxc servers.
 *						This is used to show each shard and copies of master tables located at the same server
 *						to the planner.
 * 
 * 
 * local: true/false.	Default is false.  This is used to allow local shard and master tables.
 *
 * dsn: character string.  This is used to establish connections to the server.   May include confidential information.
 *						For security, it is highly recommended to store confidential information in pgpass at $PGDATA.
 *						For local server, this is not needed.
 *
 * host: target server host name or IP address.
 * port: target server port number, default is the database default (tpically 5432)
 * dbname: target database name.
 *
 * host, port and dbname can be defined as "dsn" as well.
 */

/*
 * User mapping validator
 *
 * user: username for the target server.  If omitted, then this will be taken from "pgxc_fdw.admin_user" GUC parameter.
 * password: password for the target server.  If omitted, no password will be used, or taken from pgpass.
 *
 * In the validator, especially in "ALTER ...", all the option definitions, including existing ones, are passed to the
 * validator.  Therefore, we can check the whole thing.
 *
 * However, it is challenging to provide consistency check among pgxc_fdw objects.   In stead, we will provide a script
 * to check consistency among server, user mapping, forein table and other pgxc_fdw global options, gave at
 * CREATE FOREIGN DATA WRAPPER.
 */
PG_FUNCTION_INFO_V1(pgxc_fdw_validator);

Datum
pgxc_fdw_validator(PG_FUNCTION_ARGS)
{
    /* 第1引数: オプションのリスト (DefElem * の List に変換する) */
    List     *options_list = untransformRelOptions(PG_GETARG_DATUM(0));
    /* 第2引数: どのオブジェクトのオプションかを示すシステムカタログのOID */
    Oid       catalog = PG_GETARG_OID(1);
    ListCell *cell;
	bool found_name = false;


	/* 以下のテンプレート、Gemini から取ってきたけれど、いまいち。外側を catalog の if で囲んだほうがいいよね。*/
    foreach(cell, options_list)
    {
        DefElem *def = (DefElem *) lfirst(cell);

        /* catalog の値で分岐してチェックする */
        if (catalog == ForeignServerRelationId)
        {
            /* CREATE/ALTER SERVER の OPTIONS チェック */
			if ((strcmp(def->defname, "master") == 0) ||		/* Master srever: represents pgxc_cluster */
					(strcmp(def->defname, "local") == 0))		/* Local server: this server */
				defGetBoolean(def);
			else if ((strcmp(def->defname, "dsn") == 0) ||
					(strcmp(def->defname, "host") == 0) || 
					(strcmp(def->defname, "port") == 0) ||
					(strcmp(def->defname, "dbname") == 0))
				continue;
			else
				elog(ERROR, "Pgxc_fdw: server's option \"%s\" is invalid.", def->defname);
        }
        else if (catalog == UserMappingRelationId)
        {
            /* CREATE/ALTER USER MAPPING の OPTIONS チェック */
			if ((strcmp(def->defname, "user") == 0) ||
				(strcmp(def->defname, "password") == 0))
				continue;
			else
				elog(ERROR, "Pgxc_fdw: User Mapping's option \"%s\" is invalid.", def->defname);
        }
        else if (catalog == ForeignTableRelationId)
        {
            /* CREATE/ALTER FOREIGN TABLE の OPTIONS チェック */
			if (strcmp(def->defname, "node") == 0)
			{
				/* Check if the specified node exists */
				if (!existsNode(defGetString(def)))
					elog(ERROR, "Pgxc_fdw: Server \"%s\" specified with \"node\" option does not exist.", defGetString(def));
			}
			else if (strcmp(def->defname, "table_name") == 0)
				found_name = true;
			else if (strcmp(def->defname, "schema_name") == 0)
				continue;
			else
				elog(ERROR, "Pgxc_fdw: Foreign table option \"%s\" is invalid.", def->defname);
        }
        else if (catalog == AttributeRelationId)
        {
            /* 外部テーブルのカラム単位の OPTIONS チェック（必要な場合） */
        }
        else if (catalog == ForeignDataWrapperRelationId)
        {
            /* CREATE/ALTER FOREIGN DATA WRAPPER の OPTIONS チェック（必要な場合） */
        }
    }

	/* Global check */
	if (catalog == ForeignTableRelationId)
	{
		if (found_name == false)
			elog(ERROR, "Pgxc_fdw: In foreign table definition, \"node\" option is mandatory.");
	}

    PG_RETURN_VOID();
}

/*
 * Transaction callback.
 *
 * In pgxc_fdw, we use implicit 2PC to maintain write consistency among more than one database server.
 * To do this, we do the following.
 *
 * In root transaction, we don't use implicit 2PC.   Instead, we capture COMMIT/ABORT/PREPARE/Error.
 * In the root transaction, if no 2PC is issued from application, root transaction follows this.
 * Before COMMIT, we issue PREPARE FOR COMMIT to remote transactions invoked from this root transaction.
 * Then when COMMIT succeeds (after COMMIT), we issue COMMIT PREPARED to all of these.
 * When  COMMIT fails (ABORT is csaptured), we issue ABORT to all of these.
 * In this way, we can maintain global write consistency without using 2PC at the root transaction.
 * In child transactions, explicit PREPARE FOR COMMIT is issued and they can follow conventional transaction handling.
 * Child transaction can have its own child.   In this case, such child issuues PREPARE FOR COMMIT to grand child transactions
 * as well.
 *
 * PgxcPgproc has this status.   Please note that PgxcPgproc is assigned only when pgxc_fdw module is called to handle pgxc_fdw
 * foreign tables.   Once allocated, this PgxcPgproc will remain until the backend terminates.   At the end  of a transaction,
 * status of PgxcPgproc will be reset to 
 *
 * Note: RegisterXactCallback() can register more than one callbacks from the same or different modules.  In this case,
 *	last registered callback will be called first.
 */

static void at_begin_remoteConn(void)
{
	pgxcRemoteConn	*curr;

	for(curr = pgxcRemoteConn; curr; curr = curr->next)
		curr->used_in_this_txn = false;
}

char *pgxc_last_prepare_xid;

static void
pgxc_xact_callback(XactEvent event, void *arg)
{
	PGConn	*curr_conn;

	switch (event)
	{
        case XACT_EVENT_START:
            /* At the start of the transaction. */
            elog(DEBUG5, "Pgxc_fdw: transaction start. Cleaning up remote conn info.");
			/* myRemoteConn から接続をたどり、データを初期化する。conn がNULLなものは除去する。 */
            break;

        case XACT_EVENT_PRE_COMMIT:
            /* Just before commit.  Reporting "ERROR" leads to XACT_EVENT_ABORT */
            elog(DEBU5, "Pgxc_fdw: about to start. Begin remote 2PC as needed.");
			/* トランザクションの状態を調べ、必要に応じてリモートの 2PC を開始する */
			/*
			 * リモート2PC がエラーになったら、elog で ERROR を返し、XACT_EVENT_ABORT
			 * が発火するようにする。
			 */
            break;

        case XACT_EVENT_PARALLEL_PRE_COMMIT:
            /* パラレルワーカーでのコミット直前 */
            break;

        case XACT_EVENT_COMMIT:
            /* Affter commit.  Must not issue "ERROR" in elog(). */
			/* Issue "PREPARE FOR COMMIT * to remote servers if needed */
			elog(DEBUG5, "Pgxc_fdw: transaction committed. COMMIT remote transaction as needed.");
			/* リモートのTXをcommitしていく。失敗したら、WARNINGを返し、手動でリモートTXNの回復を促す */
            break;

        case XACT_EVENT_PARALLEL_COMMIT:
            /* パラレルワーカーでのコミット完了後 */
            break;

        case XACT_EVENT_ABORT:
            /* アボート（ロールバック）時 */
            elog(LOG, "Pgxc_fdw: tarnsaction aborted.  Cleaning up remote transaction as needed.");
			/* リモートトランザクションをすべてABORTしていく */
            break;

        case XACT_EVENT_PARALLEL_ABORT:
            /* パラレルワーカーでのアボート時 */
            break;

        case XACT_EVENT_PRE_PREPARE:
            /* 2相コミット(PREPARE TRANSACTION)の直前 */
            elog(LOG, "Pgxc_fdw: PREPARE TEANSACTION start.");
			/* ここは特にやることはない。リモートの PREPARE は XACT_EVENT_PREPARE で実行する。*/
            break;

        case XACT_EVENT_PREPARE:
            /* After PREPARE TRANSACTION */
			/*
			 * This transaction's PREPARE is successful.
			 * Issue PREPARE TRANSACTION to remote connections  if needed.
			 *
			 * We need to save prepare xid for later use.
			 */
            elog(LOG, "Pgxc_fdw: PREPARE: issuing PREPARE TRANSACTION to remote connections.");
            break;

        default:
            break;
    }
}


/*
 * Subtransaction callback
 */
static void pgxc_dfw_subxact_callback(SubXactEvent event,
		SubTransactionId mySubid, SubTransactionId parentSubid, void *arg)
{
	switch (event)
    {
        case SUBXACT_EVENT_START_SUB:
            /* SAVEPOINT などでサブトランザクションが開始された時の処理 */
            elog(DEBUG1, "SubXact started: mySubid=%u, parentSubid=%u",
                 mySubid, parentSubid);
            break;

        case SUBXACT_EVENT_PRE_COMMIT_SUB:
            /* コミット直前の検証など（必要であればここで ereport(ERROR) 可能） */
            break;

        case SUBXACT_EVENT_COMMIT_SUB:
            /* サブトランザクションが正常終了した時の処理（状態を親に引き継ぐ等） */
            elog(DEBUG1, "SubXact committed: mySubid=%u, parentSubid=%u",
                 mySubid, parentSubid);
            break;

        case SUBXACT_EVENT_ABORT_SUB:
            /* ROLLBACK TO SAVEPOINT などでロールバックされた時の後始末 */
            elog(DEBUG1, "SubXact aborted: mySubid=%u, parentSubid=%u",
                 mySubid, parentSubid);
            /* 例: mySubid に紐づけて確保していた独自リソースの解放など */
            break;
    }
}

static void pgxc_clean_conn(bool can_issue_error)
{
}
