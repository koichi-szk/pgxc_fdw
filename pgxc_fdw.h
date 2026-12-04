/*
 *============================================================================
 *
 * pgxc_fdw global definitions/variables
 *
 * global definitions,
 * shared memory structure,
 * 
 *
 *============================================================================
 */

#ifndef PGXC_FDW_H
#define PGXC_FDW_H

#include "postgres.h"
#include "fmgr.h"
#include "libpq-fe.h"

#define PGXC_NAMELEN (64 + 1)
#define	PGXC_MAX_STRING	1024

/*
 * Remote transaction wait information -- in shmem -- needed by deadlock detection worker
 * This is used to track remote WfG and does not need any existing PGConn.
 * Connection used to obtain remote WfG will be obtained by deadlock detection worker.
 * For this reason, blocking remote transaction information does not include PGConn
 * to this server.
 */

typedef struct pgxcRemoteWaiting
{
	struct pgxcRemoteWaiting	*next;
	struct pgxcRemoteWaiting	*prev;
	Oid							server;	/* Server oid waiting */
	pid_t						pid;	/* Pid of blockingg backend */
} pgxcRemoteWaiting;

/* pgxcRemoteWait pool */
extern pgxcRemoteWaiting	*pgxcRemoteWaitPool;
extern pgxcRemoteWaiting	*pgxcRemoteWaitInUse;

/*
 * pgxcRemoteConn -- connection from this backend to remotes
 * Should be local to this backend.
 *
 * This connection may survive transaction termination, depending upon
 * pgxc_fdw.persistent_conn
 */
typedef struct pgxcRemoteConn
{
	struct pgxcRemoteConn	*next;				/* Bidirectional pointer is needed to remove this */
	struct pgxcRemoteConn	*prev;				/* Bidirectional pointer is needed to remove this */
	PGConn					*conn;				/* Shoud not NULL. If this must be cleand up when connection is closed. */
	Oid						server;				/* Target server, zero when undef */
	pid_t					pid;				/* PID of the remote backend. */
	char					*prepareTxnXid;		/* Xid used in this prepare statement. */
	bool					already_prepared;	/* Prepared in XACT_EVENT_PREPARE */
	bool					used_in_this_txn;	/* Used to decide whether issue 2PC or not */
} pgxcRemoteConn;

/*
 *Palloc()'ed and chained in this backend heap.
 */
extern pgxcRemoteConn	*myRemoteConn;	/* Specific to the backend */

typedef enum pgxcBackendType
{
	PGXC_FDW_UNDEF = 0,	/* Not pgxc_fdw backends */
	PGXC_FDW_ROOT,		/* pgxc_fdw root backend */
	PGXC_FDW_CHILD,		/* pgxc_fdw child backend */
	PGXC_FDW_END
} pgxcBackendType;

/* Additional PGPROC information */

typedef struct pgxcPgproc
{
	struct	pgxcPgproc	*next;
	struct	pgxcPgproc	*prev;
	pid_t				myPid;
	pgxcBackendType		backend_type;
	pgxcRemoteWaitng	*remoteBlocker;
	/*
	 * Indicates if PREPARE has been issuued to remote connections before commit
	 * This is set only when PREPARE TRANSACTION is successful for all the needed nodes
	 * Each connection's status is set in pgxcRemoteConn.
	 */
	bool				isPrepareIssued;
} pgxcPgproc;

extern pgxcPgproc	*pgxcProcPool;
extern pgxcPgproc	*pgxcProcInUse;


/* Shared Memory structure */
typedef struct pgxcShmem
{
	LWLock			*lock;
	int				num_pgxcPgproc;
	int				num_pgxcRemoteConn;
	pgxcPgproc		*pgxc_pgproc;
	pgxcRemoteWait	*pgxc_remoteWait;
} pgxcShmem;

/* External functions */
pgxcPgproc *assignPgxcPgproc(void);
void returnPgxcPgproc(pgxcPgproc *pgxc_pgproc);

#endif
