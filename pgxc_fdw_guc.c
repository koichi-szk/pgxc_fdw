/*
 *============================================================================
 *
 * pgxc_fdw GUC variables
 *
 *============================================================================
 */

#include "postgres.h"
#include "fmgr.h"
#include "pgxc_fdw.h"
#include "utils/elog.h"
#include "utils/memutils.h"
#include "pg_config_manual.h"

#define NAMEDATALEN	64
#define MAXPATH	1024


/*
 * Actual GUC values
 */
char	pgxc_admin_user[NAMEDATALEN];
char	pgxc_cluster_name[NAMEDATALEN];
char	pgxc_app_name[NAMEDATALEN];
char	pgxc_prepare_prefix[FUNC_MAX_ARGS];
int		pgxc_max_transactions;
bool	pgxc_persistent_conn;

/*
 * Configure pgxc_fdw GUC parameters.
 */
void
pgxc_set_guc(void)
{
	/*  pgxc_fdw.admin_user */
	DefineCustomStringVariable(
		"pgxc_fdw.admin_user",		/* Parameter name */
									/* Short description */
		"Sets pgxc_cluster administrator db user name.",
									/* Long description */
		NULL,
		&pgxc_admin_user,			/* Pointer to store the value */
		"pgxc_admin",				/* Default value */
		PGC_SUSET,					/* Only superuser */
		0,							/* Flag */
		NULL,						/* Check_hook */
		NULL,						/* Assign_hook */
		NULL						/* Show_hook */
	);
	/* Cluster name */
	DefineCustomStringVariable(
		"pgxc_fdw.cluster_name",	/* Parameter name */
									/* Short description */
		"Name of pgxc_fdw cluster.",
									/* Long description */
		"Name of pgxc_fdw cluster.  Must be the same among all the pgxc_fdw cluster nodes.",
		&pgxc_cluster_name,			/* Pointer to store the value */
		"pgxc_cluster",				/* Default value */
		PGC_POSTMASTER,				/* Only superuser */
		0,							/* Flag */
		NULL,						/* Check_hook */
		NULL,						/* Assign_hook */
		NULL						/* Show_hook */
	);
	/* String used to create transaction-id in internal PREPARE TRANSACTION name */
	/* This value will be concatinated with XID of the parent transaction */
	DefineCustomStringVariable(
		"pgxc_fdw.prepare_prefix",	/* Parameter name */
									/* Short description */
		"Prefix for internal 2PC transaction-id.",
									/* Long description */
		"Not recommended to change this among there's any outstanding internal prepared transactions",
		&pgxc_prepare_prefix,		/* Pointer to store the value */
		"pgxc_fdw_tid_",			/* Default value */
		PGC_POSTMASTER,				/* Only superuser */
		0,							/* Flag */
		NULL,						/* Check_hook */
		NULL,						/* Assign_hook */
		NULL						/* Show_hook */
	);
	/* Application name of the pgxc_fdw client */
	DefineCustomStringVariable(
		"pgxc_fdw.pgxc_app_name",	/* Parameter name */
									/* Short description */
		"Name of pgxc_fdw internal backend.",
									/* Long description */
		"User applications and other clients should not use this application name. "
		"This parameter value must be same in all the pgxc_fdw cluster nodes.",
		&pgxc_app_name,		/* Pointer to store the value */
		"pgxc_fdw",			/* Default value */
		PGC_POSTMASTER,				/* Only superuser */
		0,							/* Flag */
		NULL,						/* Check_hook */
		NULL,						/* Assign_hook */
		NULL						/* Show_hook */
	);
	/* pgxc_fdw.max_transactions */
	DefineCustomIntVariable(
        "pgxc_fdw.max_transactions",	/* Paramere name */
										/* Short description */
        "Sets max pgxc_transactions in this node.",
        NULL,                          /* Long descriptions */
        &pgxc_max_transactions,			/* Pointer to store the value */
        100,							/* Default value */
        10,								/* Minimum value */
        INT_MAX,						/* Maximm value */
        PGC_POSTMASTER,					/* Change requests database restart */
        0,								/* Flags */
        NULL,							/* check_hook */
        NULL,							/* assign_hook */
        NULL							/* show_hook */
    );
	/* pgxc_fdw.max_remote_conn */
	DefineCustomIntVariable(
        "pgxc_fdw.max_remote_conn",		/* Paramere name */
										/* Short description */
        "Max pgxc_fdw remote connections from this server.",
        NULL,                          /* Long descriptions */
        &pgxc_max_transactions,			/* Pointer to store the value */
        100,							/* Default value */
        10,								/* Minimum value */
        INT_MAX,						/* Maximm value */
        PGC_POSTMASTER,					/* Change requests database restart */
        0,								/* Flags */
        NULL,							/* check_hook */
        NULL,							/* assign_hook */
        NULL							/* show_hook */
    );
	DefineCustomBoolVariable(
        "pgxc_fdw.persistent_conn",         /* Parameter name */
											/* Short description */
        "Enable datanode connection to survive transaction",
        NULL,                               /* Long descriptions. */
        &pgxc_persistent_conn,				/* Pointer to store the value */
        true,								/* Default */
        PGC_USERSET,						/* Can users change this */
        0,                                  /* Flags */
        NULL,                               /* check_hook - need to implement though. */
											/* Should not allow disable this within the transaction blck and */
											/* if remote connections exist */
        NULL,                               /* assign_hook */
        NULL                                /* show_hook */
    );

}

/*
 * Check valueof pgxc_fdw.persistent_conn GUC value.
 *
 * Error when remote conn already exists.
 */
bool    pgxc_check_persistent_conn(bool *newval, void **extra, GucSource source)
{
	/*
	 * "true" is allowed at any time.  No problem even if old value is "true" and there's
	 * existing remote conn.
	 */
	if (*newval == false)
	{
		if (myRemoteConn)
		{
			elog(WARNING, "Pgxc_fdw: already exists remote conn in this backend.  Cannot change this value now.  "
					"Try to use pgxc_fdw.clean_conn() function to cleanup existing remote connection.");
		}
		return false;
	}
	return true;
}

