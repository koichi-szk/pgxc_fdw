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

#define PGXC_NAMELEN (64 + 1)

/* Additional PGPROC information */
/* Actual definition will be in pgxc_fdw_internal.h */
typedef struct pgxc_pgproc PGXC_PGPROC;

typedef enum PGXC_BACKEND_TYPE
{
	UNDEF = 0,		/* Not pgxc_fdw backends */
	PGXC_FDW_ROOT,	/* pgxc_fdw root backend */
	PGXC_FDW_CHILD,	/* pgxc_fdw child backend */
	END
} PGXC_BACKEND_TYPE;


#endif
