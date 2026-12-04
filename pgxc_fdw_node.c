/*
 * Handles postgreSQL pg_foreign_servers catalog  related information.
 */
#include "pgxc_fdw_node.h"

static char *
build_conn_string(Oid serveid, ConnStringRC *rc)
{
	/*
	 * 現在のセッションの実効ユーザーID -> 初期化して共通化したほうがいいかも
	 * いや、SET ROLE で変えられると困るので、呼ばれた時の role を使うほうがいい
	 */

	Oid          userid = GetUserId(); 
    UserMapping *um;
    ListCell    *lc;
    char        *username = NULL;
    char        *password = NULL;
	char		*dbname = NULL;
	char		*hostname = NULL;
	char		*port = NULL;
	char		*dsn = NULL;
	char		conn_string[PGXC_MAX_STRING];

	ForeignServer	*server;

	

    /* 1. UserMapping 構造体を取得（該当ユーザー -> PUBLIC の順で自動検索） */
    um = GetUserMapping(userid, serverid);

    /* 2. um->options (List of DefElem) を走査してオプション値を取得 */
    foreach(lc, um->options)
    {
        DefElem *def = (DefElem *) lfirst(lc);

        if (strcmp(def->defname, "user") == 0)
            username = defGetString(def);
        else if (strcmp(def->defname, "password") == 0)
            password = defGetString(def);
    }

	/* Foreign Server を調べる */
	server = GetForeignServer(serverid);

    /* 2. server->options (List of DefElem *) をループして各オプションを取り出す */
	*rc = CONN_STRING_OK;
	
    foreach(lc, server->options)
    {
        DefElem *def = (DefElem *) lfirst(lc);
        char    *optname = def->defname;        /* オプション名 (例: "host", "dbname") */
        char    *optval  = defGetString(def);   /* オプション値 (例: "127.0.0.1") */

		/*
		 * Cluster タイプのサーバは、代表サーバなので、connection string はない。
		 * Local タイプのサーバの場合は、このバックエンドで処理するので、connection string はない。
		 */
		/*
		 * Cluster タイプのサーバの場合は、NULL文字列を返す。
		 * Local タイプのサーバの場合は、NULL文字列を返す。
		 * いずれの場合も rc に原因コードを書く。
		 */
		if ((strcmp(optname), "dsn") == 0)
			dsn = pstrdup(optval);
		else if ((strcmp(optname), "host") == 0)
			host = pstrdup(optval);
		else if ((strcmp(optname), "port") == 0)
			port = pstrdup(optval);
		else if ((strcmp(optname), "dbname") == 0)
			dbname = psgrdup(optval);
		else if ((strcmp(optname), "master") == 0)
		{
			*rc = CONN_STRING_MASTER;
			elog(DEBUG1, "Pgxc_fdw: the server is \"master server\" and does not have connection string.");
			return NULL;
		}
		else if ((strcmp(optname), "local") == 0)
		{
			*rc = CONN_STRING_LOCAL;
			elog(DEBUG1, "Pgxc_fdw: the server is \"local server\" and does not have connection string.");
			return NULL;
		}

        /* 取得したキーと値を使った処理 */
        elog(DEBUG1, "option: %s = %s", optname, optval);
    }
	snprintf(conn_string, PGXC_MAX_STRING, "host=%s port=%s dbname=%s application_name=%s %s", host, port, dbname, pgxc_app_name, dsn);
    elog(DEBUG1, "Pgxc_fdw: foreign server: \"%s\", dsn: \"%s\"", server->servername, dsn);
	return pstrdup(conn_string);
}

static PGconn *
pgxc_check_connect(const char *connstr)
{
    PGconn *conn;

    conn = PQconnectdb(connstr);
    if (conn == NULL || PQstatus(conn) == CONNECTION_BAD)
    {
        elog(ERROR, "Pgxc_fdw: Failed to connect to remote database \"%s\" not reacheable.",
                connstr);
		if (conn)
			PQfinish(conn);
        return NULL;
    }
	
    return conn;
}

/*
 * Allow multiple connection to the same remote server.
 */
pgxcRemoteConn *
pgxc_addRemoteConn(Oid serverid)
{
	pgxcRemoteConn	*remoteConn;
	char *conn_str;
	ConnStringRc	rc;
    PGresult    *res;

	/*
	 * Allocate pgxcRemoteConn
	 */
	remoteConn = palloc(sizeof(pgxcRemoteConn));
	memset(remoteConn, 0, sizeof(pgxcRemoteConn));

	/* Make chain */
	if(myRemoteConn == NULL)
		myRemoteConn = remoteConn;
	else
	{
		remoteConn->next = myRemoteConn;
		myRemoteConn->next->prev = remoteConn;
	}
	/* Build connection string */
	conn_str = build_conn_string(serveid, &rc);
	if (conn_str == NULL && rc != CONN_STRING_OK)
	{
		/* Wrong server, we cannot connect to them */
		if (rc == CONN_STRINIG_LOCAL)
			elog(ERROR, "Pgxc_fdw: specified server is LOCAL. Not eligible to connect.");
		else if (rc == CONN_STRING_MASTER)
			elog(ERROR, "Pgxc_fdw: specified server is MASTER. Not eligible to connect.");
	}
	remoteConn->conn = pgxc_check_connect(conn_str);

	/* Get PID of the remote backend */
    res = PQexec(conn, "SELECT pg_backend_pid();");
    if (res == NULL || PQresultStatus(res) != PGRES_TUPLES_OK)
        elog(ERROR, "Cannot get remote session pid. %s\n", res ? PQresultErrorMessage(res) : "");
    remoteConn->pid = atoi(PQgetvalue(res, 0, 0));
    PQclear(res);

	return remoteConn;
}

void
pgxc_dropRemoteConn(pgxcRemoteConn *remoteConn)
{
	if (remoteConn->conn)
		PQfinish(remoteConn->conn);
	/* Modify chain */
	if (remoteConn->prev == NULL && remoteConn->next == NULL)
		myRemoteConn = NULL;
	else
	{
		if (remoteConn->prev == NULL)
		{
			myRemoteConn = remoteConn->next;
			remoteConn->next->prev = NULL;
		}
		else if (remoteConn->next = NULL)
			remoteConn->prev->next = NULL;
		else
		{
			remoteConn->next->prev = remoteConn;
			remoteConn->prev->next = remoteConn;
		}
	}
	pfree(*remoteConn);
}
