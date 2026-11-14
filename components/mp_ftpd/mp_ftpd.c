/*
 * vsftpd-style FTP honeypot (3.0.3 protocol behaviour) — control session.
 *
 * Reply texts and sequencing follow ~/vsftpd-3.0.3 (prelogin.c /
 * postlogin.c / features.c): 220 greeting, USER/PASS flow, FEAT list,
 * SYST, PWD/CWD over the persona's fake filesystem, read-only RETR/LIST
 * and 550 for writes. The PASV data channel and the connection limits
 * (CVE-2021-30047's 421 signature) live in mp_ftpd_data.c.
 *
 * Events: ftp.login_attempt, ftp.command, ftp.download, ftp.disconnect.
 */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "mp_core.h"
#include "mp_ftpd.h"
#include "mp_ftpd_behavior.h"
#include "mp_ftpd_internal.h"
#include "mp_linekit.h"
#include "mp_log.h"

static const char *TAG = "mp_ftpd";

#define FTP_LINE_MAX 512


/* ------------------------------------------------------------ replies ---- */

static int reply(ftp_t *f, int code, const char *msg)
{
    char buf[640];
    int n = snprintf(buf, sizeof(buf), "%d %s\r\n", code, msg);
    return mp_conn_send(f->conn, buf, (size_t)n);
}

static void log_cmd(const mp_session_t *sess, const char *cmd)
{
    mp_evt_t e;
    mp_evt_begin(&e, sess, "ftp", "ftp.command");
    mp_evt_str(&e, "cmd", cmd);
    mp_evt_send(&e);
}

/* ------------------------------------------------------ fs rendering ---- */

static bool resolve(ftp_t *f, const char *arg, char *out, size_t len)
{
    return mpfs_normalize(f->cwd, arg, out, len);
}

/* one "ls -l" style line, same rendering as the shell */
static void list_line(mp_conn_t *c, const mpfs_node_t *node, const char *name)
{
    char buf[256];
    uint32_t size = node->size;
    if (!size) {
        size = node->type == MPFS_DIR ? 4096
                                      : (uint32_t)strlen(node->content);
    }
    snprintf(buf, sizeof(buf), "%s 1 %s %s %6u %s %s\r\n",
             node->mode ? node->mode
                        : (node->type == MPFS_DIR ? "drwxr-xr-x" : "-rw-r--r--"),
             node->owner ? node->owner : "root",
             node->group ? node->group : "root",
             (unsigned)size,
             node->date ? node->date : "Oct  1 09:00",
             name);
    mp_conn_send(c, buf, strlen(buf));
}

/* ------------------------------------------------------------ commands ---- */

static void cmd_user(ftp_t *f, const char *arg)
{
    snprintf(f->user, sizeof(f->user), "%s", arg ? arg : "");
    f->has_user = true;
    reply(f, 331, "Please specify the password.");
}

static void cmd_pass(ftp_t *f, const char *arg)
{
    const char *pass = arg ? arg : "";
    bool ok = f->has_user &&
              mp_persona_creds_match(f->persona, f->b->creds, f->b->n_creds,
                                     f->user, pass);

    mp_evt_t e;
    mp_evt_begin(&e, f->sess, "ftp", "ftp.login_attempt");
    mp_evt_str(&e, "user", f->has_user ? f->user : "");
    mp_evt_str(&e, "pass", pass);
    mp_evt_str(&e, "result", ok ? "success" : "fail");
    mp_evt_send(&e);

    if (ok) {
        f->authed = true;
        reply(f, 230, "Login successful.");
    } else {
        reply(f, 530, "Login incorrect.");
    }
}

static void cmd_pasv(ftp_t *f)
{
    if (f->pasv < 0) {
        f->pasv = mp_ftpd_pasv_claim();
    }
    if (f->pasv < 0) {
        reply(f, 421, "Service not available, try later.");
        return;
    }
    unsigned o0 = (unsigned)(f->sess->dst_ip & 0xff);
    unsigned o1 = (unsigned)((f->sess->dst_ip >> 8) & 0xff);
    unsigned o2 = (unsigned)((f->sess->dst_ip >> 16) & 0xff);
    unsigned o3 = (unsigned)((f->sess->dst_ip >> 24) & 0xff);
    unsigned port = PASV_PORT_BASE + (unsigned)f->pasv;
    char msg[96];
    snprintf(msg, sizeof(msg), "Entering Passive Mode (%u,%u,%u,%u,%u,%u).",
             o0, o1, o2, o3, port >> 8, port & 0xff);
    reply(f, 227, msg);
}

static void cmd_list(ftp_t *f, const char *arg, bool names_only)
{
    /* Clients commonly send options such as "LIST -a /". Skip leading
     * option words and treat the remaining text as the path. */
    const char *target = arg && *arg ? arg : ".";
    while (*target == '-') {
        const char *sep = strchr(target, ' ');
        if (!sep) {
            target = ".";
            break;
        }
        while (*sep == ' ') {
            sep++;
        }
        target = *sep ? sep : ".";
    }

    char path[128];
    if (!resolve(f, target, path, sizeof(path))) {
        return;
    }
    const mpfs_node_t *node = mpfs_lookup(f->b->fs, f->b->fs_n, path);
    if (!node) {
        reply(f, 550, "Failed to open directory.");
        return;
    }

    mp_conn_t *data = mp_ftpd_pasv_accept(f);
    if (!data) {
        reply(f, 425, "Failed to establish connection.");
        mp_ftpd_pasv_finish(f);
        return;
    }
    reply(f, 150, "Here comes the directory listing.");

    if (node->type == MPFS_FILE) {
        if (names_only) {
            mp_conn_send(data, mpfs_basename(path), strlen(mpfs_basename(path)));
            mp_conn_send(data, "\r\n", 2);
        } else {
            list_line(data, node, mpfs_basename(path));
        }
    } else {
        const mpfs_node_t *kids[32];
        const size_t max_kids = sizeof(kids) / sizeof(kids[0]);
        size_t n = mpfs_children(f->b->fs, f->b->fs_n, path, kids, max_kids);
        if (n > max_kids) {
            n = max_kids; /* mpfs_children() returns the total match count. */
        }
        for (size_t i = 0; i < n; i++) {
            if (names_only) {
                mp_conn_send(data, mpfs_basename(kids[i]->path),
                             strlen(mpfs_basename(kids[i]->path)));
                mp_conn_send(data, "\r\n", 2);
            } else {
                list_line(data, kids[i], mpfs_basename(kids[i]->path));
            }
        }
    }
    mp_conn_shutdown(data);
    reply(f, 226, "Directory send OK.");
    mp_ftpd_pasv_finish(f);
}

static void cmd_retr(ftp_t *f, const char *arg)
{
    char path[128];
    if (!arg || !resolve(f, arg, path, sizeof(path))) {
        reply(f, 550, "Failed to open file.");
        return;
    }
    const mpfs_node_t *node = mpfs_lookup(f->b->fs, f->b->fs_n, path);
    if (!node || node->type != MPFS_FILE) {
        reply(f, 550, "Failed to open file.");
        return;
    }
    mp_conn_t *data = mp_ftpd_pasv_accept(f);
    if (!data) {
        reply(f, 425, "Failed to establish connection.");
        mp_ftpd_pasv_finish(f);
        return;
    }
    uint32_t size = node->size ? node->size : (uint32_t)strlen(node->content);
    char msg[192];
    snprintf(msg, sizeof(msg),
             "Opening BINARY mode data connection for %s (%u bytes).",
             path, (unsigned)size);
    reply(f, 150, msg);
    mp_conn_send(data, node->content, strlen(node->content));
    mp_conn_shutdown(data);
    reply(f, 226, "Transfer complete.");

    mp_evt_t e;
    mp_evt_begin(&e, f->sess, "ftp", "ftp.download");
    mp_evt_str(&e, "path", path);
    mp_evt_int(&e, "bytes", size);
    mp_evt_send(&e);

    mp_ftpd_pasv_finish(f);
}

static void cmd_size(ftp_t *f, const char *arg)
{
    char path[128];
    if (!arg || !resolve(f, arg, path, sizeof(path))) {
        reply(f, 550, "Could not get file size.");
        return;
    }
    const mpfs_node_t *node = mpfs_lookup(f->b->fs, f->b->fs_n, path);
    if (!node || node->type != MPFS_FILE) {
        reply(f, 550, "Could not get file size.");
        return;
    }
    char msg[32];
    snprintf(msg, sizeof(msg), "%u",
             (unsigned)(node->size ? node->size : strlen(node->content)));
    reply(f, 213, msg);
}

static void cmd_cwd(ftp_t *f, const char *arg)
{
    char path[128];
    if (!arg || !resolve(f, arg, path, sizeof(path))) {
        reply(f, 550, "Failed to change directory.");
        return;
    }
    const mpfs_node_t *node = mpfs_lookup(f->b->fs, f->b->fs_n, path);
    if (!node || node->type != MPFS_DIR) {
        reply(f, 550, "Failed to change directory.");
        return;
    }
    snprintf(f->cwd, sizeof(f->cwd), "%s", path);
    reply(f, 250, "Directory successfully changed.");
}

static void cmd_pwd(ftp_t *f)
{
    char msg[160];
    snprintf(msg, sizeof(msg), "\"%s\" is the current directory", f->cwd);
    reply(f, 257, msg);
}

/* -------------------------------------------------------------- dispatch */

/** @return false when the session should end. */
static bool ftp_dispatch(ftp_t *f, char *line)
{
    char *arg = strchr(line, ' ');
    char *cmd = line;
    if (arg) {
        *arg++ = '\0';
        while (*arg == ' ') {
            arg++;
        }
    }

    if (strcasecmp(cmd, "USER") == 0) {
        cmd_user(f, arg);
    } else if (strcasecmp(cmd, "PASS") == 0) {
        cmd_pass(f, arg);
    } else if (strcasecmp(cmd, "QUIT") == 0) {
        reply(f, 221, "Goodbye.");
        return false;
    } else if (strcasecmp(cmd, "SYST") == 0) {
        reply(f, 215, "UNIX Type: L8");
    } else if (strcasecmp(cmd, "NOOP") == 0) {
        reply(f, 200, "NOOP ok.");
    } else if (strcasecmp(cmd, "FEAT") == 0) {
        mp_send_str(f->conn,
                    "211-Features:\r\n"
                    " EPRT\r\n"
                    " EPSV\r\n"
                    " MDTM\r\n"
                    " PASV\r\n"
                    " REST STREAM\r\n"
                    " SIZE\r\n"
                    " TVFS\r\n"
                    "211 End\r\n");
    } else if (strcasecmp(cmd, "HELP") == 0) {
        mp_send_str(f->conn,
                    "214-The following commands are recognized.\r\n"
                    " ABOR ACCT ALLO APPE CDUP CWD  DELE EPRT EPSV FEAT HELP LIST MDTM MKD\r\n"
                    " MODE NLST NOOP OPTS PASS PASV PORT PWD  QUIT REIN REST RETR RMD  RNFR\r\n"
                    " RNTO SITE SIZE SMNT STAT STOR STOU STRU SYST TYPE USER XCUP XCWD XMKD\r\n"
                    " XPWD XRMD\r\n"
                    "214 Help OK.\r\n");
    } else if (!f->authed) {
        reply(f, 530, "Please login with USER and PASS.");
    } else if (strcasecmp(cmd, "PWD") == 0 || strcasecmp(cmd, "XPWD") == 0) {
        cmd_pwd(f);
    } else if (strcasecmp(cmd, "CWD") == 0 || strcasecmp(cmd, "XCWD") == 0) {
        cmd_cwd(f, arg);
    } else if (strcasecmp(cmd, "CDUP") == 0 || strcasecmp(cmd, "XCUP") == 0) {
        cmd_cwd(f, "..");
    } else if (strcasecmp(cmd, "TYPE") == 0) {
        if (arg && (arg[0] == 'I' || arg[0] == 'i')) {
            reply(f, 200, "Switching to Binary mode.");
        } else {
            reply(f, 200, "Switching to ASCII mode.");
        }
    } else if (strcasecmp(cmd, "PASV") == 0) {
        cmd_pasv(f);
    } else if (strcasecmp(cmd, "EPSV") == 0) {
        cmd_pasv(f); /* pool slots are IPv4; answer in PASV form anyway */
    } else if (strcasecmp(cmd, "LIST") == 0) {
        cmd_list(f, arg, false);
    } else if (strcasecmp(cmd, "NLST") == 0) {
        cmd_list(f, arg, true);
    } else if (strcasecmp(cmd, "RETR") == 0) {
        cmd_retr(f, arg);
    } else if (strcasecmp(cmd, "SIZE") == 0) {
        cmd_size(f, arg);
    } else if (strcasecmp(cmd, "MDTM") == 0) {
        reply(f, 213, "20261001090000");
    } else if (strcasecmp(cmd, "REST") == 0) {
        char msg[64];
        snprintf(msg, sizeof(msg), "Restart position accepted (%s).",
                 arg ? arg : "0");
        reply(f, 350, msg);
    } else if (strcasecmp(cmd, "STOR") == 0 || strcasecmp(cmd, "STOU") == 0 ||
               strcasecmp(cmd, "APPE") == 0 || strcasecmp(cmd, "DELE") == 0 ||
               strcasecmp(cmd, "MKD") == 0 || strcasecmp(cmd, "XMKD") == 0 ||
               strcasecmp(cmd, "RMD") == 0 || strcasecmp(cmd, "XRMD") == 0 ||
               strcasecmp(cmd, "RNFR") == 0 || strcasecmp(cmd, "RNTO") == 0) {
        /* write_enable=NO */
        reply(f, 550, "Permission denied.");
    } else if (strcasecmp(cmd, "PORT") == 0 || strcasecmp(cmd, "EPRT") == 0) {
        reply(f, 500, "Illegal PORT command.");
    } else if (strcasecmp(cmd, "ABOR") == 0) {
        reply(f, 225, "No transfer to ABOR.");
    } else {
        reply(f, 500, "Unknown command.");
    }
    return true;
}

/* ------------------------------------------------------------ connection */

static void ftpd_conn(mp_conn_t *conn, const mp_session_t *sess, void *arg)
{
    mp_service_t *svc = (mp_service_t *)arg;
    const mp_ftpd_behavior_t *b =
        svc->brand ? mp_brand_behavior(svc->brand, "ftpd") : NULL;
    if (!b) {
        return;
    }
    char version[MP_CFG_STR_MAX + 1];
    mp_ftpd_behavior_t effective = *b;
    effective.version = mp_persona_cfg_str(svc->persona, "ftp.version", b->version,
                                           version, sizeof(version));
    effective.max_clients = (uint8_t)mp_persona_cfg_u32(svc->persona,
                                                        "ftp.maxcli",
                                                        b->max_clients);
    effective.max_per_ip = (uint8_t)mp_persona_cfg_u32(svc->persona,
                                                       "ftp.maxip",
                                                       b->max_per_ip);
    b = &effective;

    /* CVE-2021-30047: past the connection limits vsftpd answers 421
     * (prelogin.c check_limits, verbatim strings) */
    switch (mp_ftpd_limit_admit(svc->persona, b, sess->src_ip)) {
    case 1:
        mp_send_str(conn, "421 There are too many connected users, "
                          "please try later.\r\n");
        return;
    case 2:
        mp_send_str(conn, "421 There are too many connections from your "
                          "internet address.\r\n");
        return;
    default:
        break;
    }

    ftp_t f = {
        .conn = conn,
        .sess = sess,
        .persona = svc->persona,
        .b = b,
        .cwd = "/",
        .pasv = -1,
    };

    char greet[64];
    snprintf(greet, sizeof(greet), "220 (vsFTPd %s)\r\n", b->version);
    if (mp_conn_send(conn, greet, strlen(greet)) == 0) {
        char line[FTP_LINE_MAX];
        bool open = true;
        while (open) {
            int n = mp_line_read(conn, line, sizeof(line), CTRL_TIMEOUT_MS,
                                 true, MP_LINE_ECHO_OFF);
            if (n < 0) {
                break; /* timeout / closed / aborted */
            }
            if (n == 0) {
                continue;
            }
            log_cmd(sess, line);
            open = ftp_dispatch(&f, line);
        }
    }
    mp_ftpd_pasv_finish(&f);
    mp_ftpd_limit_release(svc->persona, sess->src_ip);
}

/* ------------------------------------------------------------- lifecycle */

static esp_err_t ftpd_start(mp_service_t *svc)
{
    const mp_ftpd_behavior_t *b =
        svc->brand ? mp_brand_behavior(svc->brand, "ftpd") : NULL;
    if (!b) {
        ESP_LOGE(TAG, "brand '%s' has no ftpd behaviour",
                 svc->brand ? svc->brand->meta->id : "(null)");
        return ESP_ERR_NOT_SUPPORTED;
    }

    esp_err_t err = mp_ftpd_pasv_pool_start(mp_service_xport(svc),
                                             svc->bind.if_name);
    if (err != ESP_OK) {
        return err;
    }

    mp_listener_cfg_t cfg = {
        .vaddr = svc->bind.vaddr,
        .port = svc->bind.port,
        .if_name = svc->bind.if_name,
        .name = "ftpd",
        .persona = svc->persona ? svc->persona->id : NULL,
        .handler = ftpd_conn,
        .arg = svc,
        .xport = mp_service_xport(svc),
    };
    return mp_xport_listen(&cfg);
}

static const mp_service_ops_t s_ops = {
    .name = "ftpd",
    .proto = MP_PROTO_TCP,
    .default_port = 21,
    .start = ftpd_start,
    .stop = NULL,
};

const mp_service_ops_t *mp_ftpd_get_ops(void)
{
    return &s_ops;
}
