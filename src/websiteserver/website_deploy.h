#ifndef SRC_WEBSITESERVER_WEBSITE_DEPLOY_H
#define SRC_WEBSITESERVER_WEBSITE_DEPLOY_H

/*
 * What is live, and deploying what is next: the staff Deploy page
 * (website_site.c, /admin/deploy) and the agents' API (website_gate.c,
 * /api/deploy, an agent token with the `deploy` scope).
 *
 * The website does not build anything. It reads two files and starts one
 * command:
 *
 *   VERSION.txt                the package's own (tools/deploy/build_package.py):
 *                              commit=, content=, lane=, built= -- what is live.
 *                              In the working directory (the package root),
 *                              or TORIRS_VERSION_FILE.
 *   <state>/status.txt         key=value lines the deploy command keeps:
 *                              state= (queued|running|done|failed|refused),
 *                              step=, message=, by=, client=, from=, target=,
 *                              started=, finished=. <state> is
 *                              TORIRS_DEPLOY_STATE, else logs/deploy.
 *   <state>/current.log        the running (or last) deploy's whole log.
 *
 *   TORIRS_DEPLOY_CMD start    the command (tools/deploy/autodeploy.sh on the
 *                              NUC; the package's torirsd.ini sets it with
 *                              build_package.py --deploy-cmd), started
 *                              detached with TORIRS_DEPLOY_BY,
 *                              TORIRS_DEPLOY_CLIENT, TORIRS_DEPLOY_KICK and
 *                              TORIRS_DEPLOY_STATE in its environment. It must
 *                              return at once and do the work OUTSIDE this
 *                              process's service: the deploy restarts it.
 *
 * Unset TORIRS_DEPLOY_CMD, nothing can be started and the page says so.
 */

#include <stddef.h>

struct WebsiteDeployVersion
{
    int found;
    char package[64];
    char commit[48];
    char content[48];
    char lane[48];
    char built[48];
};

struct WebsiteDeployStatus
{
    int found;
    char state[16];
    char step[96];
    char message[256];
    char by[64];
    char client[72];
    char from[48];
    char target[48];
    char started[32];
    char finished[32];
    /** started=, as seconds since 1970 (started_epoch=); 0 when absent. */
    long long started_epoch;
};

/** The live package's VERSION.txt; `found` 0 when there is none. */
void
WebsiteDeploy_Version(struct WebsiteDeployVersion* out);

/** The deploy command's status file; `found` 0 before the first deploy. */
void
WebsiteDeploy_Status(struct WebsiteDeployStatus* out);

/** The last `cap - 1` bytes (at most) of the current deploy log, from a line
 *  start; "" when there is none. */
void
WebsiteDeploy_LogTail(
    char* out,
    size_t cap);

/** 1 when TORIRS_DEPLOY_CMD names a command. */
int
WebsiteDeploy_Configured(void);

/**
 * Start a deploy of the latest v3 for web login `who`, asked for by `client`
 * ("site" from the staff page, else the agent's client_id); `kick_players` 1
 * lets it restart the world with players on it. NULL when the command was
 * started (status.txt then tells how it goes), else a sentence saying why not.
 * The caller has checked that `who` is staff.
 */
char const*
WebsiteDeploy_Start(
    char const* who,
    char const* client,
    int kick_players);

/** The version, the status and the log tail as one JSON object, in a
 *  ToriMem_Net() allocation the caller owns; its length in `*out_len`. */
char*
WebsiteDeploy_Json(int* out_len);

#endif
