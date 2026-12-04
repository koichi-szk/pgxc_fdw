/*
 *============================================================================
 *
 * pgxc_fdw GUC variables
 *
 *============================================================================
 */

#include "postgres.h"
#include "fmgr.h"
#include "utils/guc.h"

extern char		*pgxc_admin_user;
extern char		*pgxc_cluster_name;
extern char		*pgxc_app_name;
extern char		*pgxc_prepare_prefix;
extern int		pgxc_max_transactions;
extern int		pgxc_max_remote_conn;
extern bool		pgxc_persistent_conn;


bool	pgxc_check_persistent_conn(bool *newval, void **extra, GucSource source);
void	pgxc_set_guc(void);
