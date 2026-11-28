/* mini_srv.c - see mini_srv.h. The tools are commands of the server's own shell run through the remote shell session (purr_rdterm.h): each tool is a line (or two) sent to the host and the text
 * that comes back shown on the screen. */
#include "mini_srv.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "mini_apps.h"
#include "mini_link.h"
#include "mini_px.h"
#include "mini_ui.h"
#include "mini_wifi.h"
#include "purr_rdterm.h"

#define OUT_CAP 2800

static char s_out[OUT_CAP];
static int s_out_n;
static char s_user[PURR_RDT_MAX_NAME], s_pass[65];
static int s_login_failed;
static char s_why[PURR_RDT_MAX_TEXT + 1];

static void collect(void *ctx, const char *text)
{
    (void)ctx;
    int l = (int)strlen(text);
    if (s_out_n + l >= OUT_CAP) {
        l = OUT_CAP - 1 - s_out_n;
    }
    if (l > 0) {
        memcpy(s_out + s_out_n, text, (size_t)l);
        s_out_n += l;
        s_out[s_out_n] = '\0';
    }
}

/* runs the lines on the host and returns what they printed; -1 if the link was lost */
static int run_lines(mini_shell_io_t *io, const char *const *lines, int n)
{
    s_out_n = 0;
    s_out[0] = '\0';
    for (int i = 0; i < n; i++) {
        char head[80];
        snprintf(head, sizeof(head), "$ %s\n", lines[i]);
        collect(NULL, head);
        if (io->line(io, lines[i], collect, NULL) < 0) {
            return -1;
        }
        collect(NULL, "\n");
    }
    return 0;
}

static const char *const k_tool_name[7] = {"Terminal", "System", "Memory and storage", "Apps", "Network", "Accounts", "Log out"};
static const char *const k_tool_sub[7] = {"type a command on the server", "version, board, uptime", "memory and the file system", "the installed apps", "Wi-Fi and the connection", "who is signed in, the roles", "end the session"};

static int s_node_mode;                                          /* 1: the server is a node (no network, a shell over the radio link) */
static const char *const k_node_name[7] = {"Terminal", "Node status", "Radio", "Settings", "Wi-Fi", "Pages", "Log out"};
static const char *const k_node_sub[7] = {"type a command on the node", "name, uptime, memory, setup", "the LoRa radio", "the node's settings", "put the node on a network", "services, logs, accounts, updates", "end the session"};

/* Puts the node on a Wi-Fi network: the network of this Mini in one tap, or one chosen from the list. The node joins it and keeps it (it comes back to it at every start). */
static int node_wifi(mini_shell_io_t *io)
{
    char ssid[33] = "", pass[65] = "";
    bool have = mini_wifi_saved(ssid, sizeof(ssid), pass, sizeof(pass));
    int own = have ? mini_ui_choice("Node Wi-Fi", "Put the node on this network?", ssid, "Use it", "Choose another") : 0;
    if (!own) {
        mini_ap_t ap;
        if (!mini_ui_pick_network(&ap)) {
            return 0;
        }
        snprintf(ssid, sizeof(ssid), "%s", ap.ssid);
        pass[0] = '\0';
        if (ap.secure && !mini_ui_password(ap.ssid, pass, sizeof(pass))) {
            return 0;
        }
    }
    if (strchr(ssid, '"') != NULL || strchr(pass, '"') != NULL) {
        mini_ui_status("Node Wi-Fi", "A quote mark in the name or the password", "cannot be sent to the node");
        vTaskDelay(pdMS_TO_TICKS(2400));
        return 0;
    }
    char line[180];
    snprintf(line, sizeof(line), "wifi join \"%s\" \"%s\"", ssid, pass);
    mini_ui_status("Node Wi-Fi", "The node is joining", ssid);
    const char *l[2] = {line, "wifi status"};
    int rc = run_lines(io, l, 2);
    memset(line, 0, sizeof(line));
    memset(pass, 0, sizeof(pass));
    if (rc == 0) {
        mini_ui_view("Node Wi-Fi", s_out);
    }
    return rc;
}

/* the tools of a node: a few commands of the node's own shell */
static void node_session_menu(mini_shell_io_t *io)
{
    for (;;) {
        int pick = mini_ui_menu("Node Tools", k_node_name, k_node_sub, 7);
        if (pick < 0 || pick == 6) {
            return;
        }
        int rc = 0;
        if (pick == 0) {
            for (;;) {
                char cmd[101] = "";
                if (!mini_ui_text("Node command", "type a command (help lists them)", cmd, sizeof(cmd), false) || cmd[0] == '\0') {
                    break;
                }
                const char *l[1] = {cmd};
                if (run_lines(io, l, 1) != 0) {
                    rc = -1;
                    break;
                }
                mini_ui_view("Node", s_out);
            }
        } else if (pick == 4) {
            rc = node_wifi(io);
        } else if (pick == 5) {                                   /* the node's own pages, painted from its description */
            rc = mini_apps_run(io);
            if (rc == 1) {
                mini_ui_status("Node Tools", "This node has no pages", "yet");
                vTaskDelay(pdMS_TO_TICKS(1800));
                rc = 0;
            }
        } else {
            static const char *const line[3] = {"node", "radio status", "settings list"};
            const char *l[1] = {line[pick - 1]};
            rc = run_lines(io, l, 1);
            if (rc == 0) {
                mini_ui_view(k_node_name[pick], s_out);
            }
        }
        if (rc != 0) {
            mini_ui_status("Node Tools", "The link to the node was lost", "log in again");
            vTaskDelay(pdMS_TO_TICKS(2200));
            return;
        }
    }
}

static void session(mini_shell_io_t *io, void *ctx)
{
    (void)ctx;
    if (io->login(io, s_user, s_pass, s_why, sizeof(s_why)) != 0) {
        s_login_failed = 1;
        return;
    }
    memset(s_pass, 0, sizeof(s_pass));
    if (s_node_mode) {
        node_session_menu(io);
        return;
    }
    for (;;) {
        int pick = mini_ui_menu("Server Tools", k_tool_name, k_tool_sub, 7);
        if (pick < 0 || pick == 6) {
            return;
        }
        int rc = 0;
        switch (pick) {
        case 0: {                                                 /* a command typed here, run there, until Back */
            for (;;) {
                char cmd[101] = "";
                if (!mini_ui_text("Server command", "type a command (help lists them)", cmd, sizeof(cmd), false) || cmd[0] == '\0') {
                    break;
                }
                const char *l[1] = {cmd};
                if (run_lines(io, l, 1) != 0) {
                    rc = -1;
                    break;
                }
                mini_ui_view("Server", s_out);
            }
            break;
        }
        case 1: {
            const char *l[4] = {"version", "info", "uptime", "mem"};
            rc = run_lines(io, l, 4);
            break;
        }
        case 2: {
            const char *l[2] = {"mem", "df"};
            rc = run_lines(io, l, 2);
            break;
        }
        case 3: {                                                 /* the apps the server serves, painted here; else the plain list */
            int ar = mini_apps_run(io);
            if (ar == 1) {
                const char *l[1] = {"apps"};
                rc = run_lines(io, l, 1);
            } else {
                rc = ar;
            }
            break;
        }
        case 4: {
            const char *l[2] = {"net", "wifi list"};
            rc = run_lines(io, l, 2);
            break;
        }
        default: {
            const char *l[2] = {"whoami", "id"};
            rc = run_lines(io, l, 2);
            break;
        }
        }
        if (rc != 0) {
            mini_ui_status("Server Tools", "The link to the server was lost", "log in again");
            vTaskDelay(pdMS_TO_TICKS(2200));
            return;
        }
        if (pick != 0) {
            mini_ui_view(k_tool_name[pick], s_out);
        }
    }
}

void mini_srv_run(void)
{
    purr_link_peer_t p;
    if (!mini_px_have_paired() || !mini_px_paired_host(&p)) {
        mini_ui_status("Server Tools", "No server is paired", "pair one with VirtualGPU first");
        vTaskDelay(pdMS_TO_TICKS(2200));
        return;
    }
    s_node_mode = p.ip == 0;                                     /* heard only over the radio: a node, with no network of its own */
    if (!s_node_mode && !mini_wifi_up()) {
        mini_ui_status("Server Tools", "Join your Wi-Fi network first", "Settings, then Wi-Fi");
        vTaskDelay(pdMS_TO_TICKS(2400));
        return;
    }
    if (!mini_ui_text(s_node_mode ? "Node Tools" : "Server Tools", "account on the server", s_user, sizeof(s_user), false) || s_user[0] == '\0') {
        return;
    }
    if (!mini_ui_text(s_node_mode ? "Node Tools" : "Server Tools", "its password", s_pass, sizeof(s_pass), true) || s_pass[0] == '\0') {
        return;
    }
    mini_ui_status(s_node_mode ? "Node Tools" : "Server Tools", "Connecting", "and signing in");
    s_login_failed = 0;
    int r = s_node_mode ? mini_link_node_shell(p.id, session, NULL) : mini_link_shell(session, NULL);
    if (r != 0) {
        mini_ui_status("Server Tools", "Could not reach it", s_node_mode ? "is it in range and set up?" : "is it in range, and is its shell on?");
        vTaskDelay(pdMS_TO_TICKS(2600));
        memset(s_pass, 0, sizeof(s_pass));
        return;
    }
    if (s_login_failed) {
        mini_ui_status("Server Tools", "It said:", s_why);
        vTaskDelay(pdMS_TO_TICKS(2800));
    }
    memset(s_pass, 0, sizeof(s_pass));
}
