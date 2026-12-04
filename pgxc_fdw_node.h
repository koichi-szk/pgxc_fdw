#include "postgres.h"

#include <unistd.h>

#include "access/xlog.h"
#include "catalog/pg_type.h"
#include "commands/defrem.h"
#include "foreign/foreign.h"
#include "funcapi.h"
#include "mb/pg_wchar.h"
#include "miscadmin.h"
#include "pgstat.h"
#include "utils/builtins.h"
#include "utils/memutils.h"

#include "pgxc_fdw.h"

/* build_conn_string の結果の値 */
typedef enum ConnStringRC
{
	CONN_STRING_OK =	0,
	CONN_STRING_LCOAL,
	CONN_STRING_MASTER,
	CONN_STRING_END
} ConnStringRC;

pgxcRemoteConn  *pgxc_addRemoteConn(Oid serverid);
void			pgxc_dropRemoteConn(pgxcRemoteConn *remoteConn);

