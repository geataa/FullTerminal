#include "mcp/McpServer.h"
#include "mcp/McpPrompt.h"
#include "mcp/Json.h"
#include "model/Inventory.h"
#include "model/K8sManager.h"
#include "model/SnippetModel.h"
#include "model/TunnelModel.h"
#include "database/Database.h"
#include "services/KeyGenService.h"
#include "services/KnownHostsService.h"
#include "transport/agentless/AgentlessExecutor.h"
#include "core/Platform.h"
#include "core/Settings.h"
#include "core/ShellProfiles.h"
#include "core/Utf8.h"
#include "core/Version.h"
#include "mcp/McpBridge.h"

#include <iostream>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <thread>
#include <fstream>
#include <ctime>
#if defined(_WIN32)
#include <io.h>
#include <fcntl.h>
#include <windows.h>
#endif

namespace ft {

namespace {

thread_local bool g_httpRequest = false;

// Exe'nin yanindaki portable_data. Istemci (Claude Code) sunucuyu kendi proje klasorunde
// baslatir; goreli yol GUI'den farkli bir envanteri okur ve kullanicinin reposuna yazardi.
const std::wstring& DataDir() {
    static const std::wstring dir = PortableDataDir();
    return dir;
}

// GUI'deki degisiklikler calisan sunucuya da yansisin diye her istekte yeniden okunur.
Settings LoadSettings() {
    Settings cfg;
    cfg.Load(DataDir());
    return cfg;
}

bool ServerEnabled(const Settings& cfg) { return cfg.mcpEnabled && (g_httpRequest ? cfg.mcpHttp : cfg.mcpStdio); }
// Keyfi komut salt okunur olamaz: ft_exec her zaman yazma sayilir.
bool ExecAllowed(const Settings& cfg) { return ServerEnabled(cfg) && cfg.mcpAllowRun && !cfg.mcpReadOnly; }
bool FilesAllowed(const Settings& cfg) { return ServerEnabled(cfg) && cfg.mcpAllowFiles; }

const char* const kDisabledMsg = "MCP sunucusu ayarlarda kapali (Ayarlar > MCP).";

json::Value BuildToolsList(const Settings& cfg) {
    json::Value tools = json::Value::Array();
    if (!ServerEnabled(cfg)) return tools;

    // 1. ft_systems
    {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_systems";
        tool["description"] = "List available systems, shells, WSL distros, Docker containers, Kubernetes resources and SSH hosts in compact table format. The ID column is what 'system' accepts in the other tools.";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value f = json::Value::Object();
            f["type"] = "string";
            f["description"] = "Optional substring filter on ID, name or path";
            props["filter"] = f;

            json::Value t = json::Value::Object();
            t["type"] = "string";
            t["description"] = "Filter by type: 'all', 'local', 'wsl', 'docker', 'ssh', 'k8s'";
            props["type"] = t;
        }
        schema["properties"] = props;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // 2. ft_exec
    if (ExecAllowed(cfg)) {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_exec";
        tool["description"] = "Execute a command on a target system with timeout and automatic SkyMemory-style Context Budget Guard.";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value sys = json::Value::Object();
            sys["type"] = "string";
            sys["description"] = "Target system ID from ft_systems (e.g. 'local' (PowerShell), 'cmd', 'pwsh', 'gitbash', 'wsl:Ubuntu-24.04', 'docker:media-creator', 'k8s:default/api' (pod) or 'k8s:default/deploy/api', an SSH host ID or label, or 'ssh:user@host'). Default: 'local'";
            props["system"] = sys;

            json::Value cmd = json::Value::Object();
            cmd["type"] = "string";
            cmd["description"] = "Shell command or script to execute (PowerShell for local, sh for WSL/Docker/K8s, the login shell for SSH)";
            props["command"] = cmd;

            json::Value to = json::Value::Object();
            to["type"] = "integer";
            to["description"] = "Timeout in milliseconds (default: 15000, max: 600000). The whole process tree is killed on timeout.";
            props["timeout_ms"] = to;

            json::Value ml = json::Value::Object();
            ml["type"] = "integer";
            ml["description"] = "Max lines before context guard triggers (default: 50)";
            props["max_lines"] = ml;
        }
        schema["properties"] = props;
        json::Value req = json::Value::Array();
        req.push_back("command");
        schema["required"] = req;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // 3. ft_fs
    if (FilesAllowed(cfg)) {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_fs";
        tool["description"] = cfg.mcpReadOnly
            ? "Unified virtual filesystem operations across local, WSL, Docker, K8s and SSH systems without remote agents. Read-only mode: 'write' is disabled."
            : "Unified virtual filesystem operations across local, WSL, Docker, K8s and SSH systems without remote agents.";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value sys = json::Value::Object();
            sys["type"] = "string";
            sys["description"] = "Target system ID from ft_systems (default: 'local')";
            props["system"] = sys;

            json::Value act = json::Value::Object();
            act["type"] = "string";
            act["description"] = cfg.mcpReadOnly
                ? "Action: 'list' (directory listing), 'read' (read text file), 'info' (file metadata)"
                : "Action: 'list' (directory listing), 'read' (read text file), 'write' (write file), 'info' (file metadata)";
            props["action"] = act;

            json::Value p = json::Value::Object();
            p["type"] = "string";
            p["description"] = "Target file or directory path";
            props["path"] = p;

            if (!cfg.mcpReadOnly) {
                json::Value c = json::Value::Object();
                c["type"] = "string";
                c["description"] = "Content to write (for 'write' action)";
                props["content"] = c;
            }

            json::Value off = json::Value::Object();
            off["type"] = "integer";
            off["description"] = "Starting line offset for 'read' action (default: 0)";
            props["offset_lines"] = off;

            json::Value lim = json::Value::Object();
            lim["type"] = "integer";
            lim["description"] = "Max lines to return for 'read' or 'list' (default: 50)";
            props["limit_lines"] = lim;
        }
        schema["properties"] = props;
        json::Value req = json::Value::Array();
        req.push_back("action");
        req.push_back("path");
        schema["required"] = req;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // ft_terminal: GUI ile IPC yok; sahte basari donmesin diye listeden cikarildi.

    // 4. ft_vault
    {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_vault";
        tool["description"] = cfg.mcpReadOnly
            ? "List FullTerminal vault SSH hosts, keychain identities, and known_hosts (secrets are never returned). Read-only mode: write actions are disabled."
            : "Manage FullTerminal vault SSH hosts, keychain identities, SSH key generation, ~/.ssh config import, and known_hosts (secrets are write-only and never returned).";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value act = json::Value::Object();
            act["type"] = "string";
            act["description"] = cfg.mcpReadOnly
                ? "Action: 'list', 'get_host', 'list_known_hosts'"
                : "Action: 'list', 'get_host', 'list_known_hosts', 'add_host', 'update_host', 'remove_host', 'add_identity', 'update_identity', 'remove_identity', 'generate_key', 'remove_known_host', 'import_ssh_config'";
            props["action"] = act;

            json::Value flt = json::Value::Object();
            flt["type"] = "string";
            flt["description"] = "Optional search filter (for list / list_known_hosts)";
            props["filter"] = flt;

            json::Value grp = json::Value::Object();
            grp["type"] = "string";
            grp["description"] = "Host group name (filter for list, or group assignment for add_host/update_host)";
            props["group"] = grp;

            json::Value hid = json::Value::Object();
            hid["type"] = "string";
            hid["description"] = "Host or Identity ID (or label/address for get_host)";
            props["id"] = hid;

            if (!cfg.mcpReadOnly) {
                json::Value lbl = json::Value::Object();
                lbl["type"] = "string";
                lbl["description"] = "Host display label";
                props["label"] = lbl;

                json::Value addr = json::Value::Object();
                addr["type"] = "string";
                addr["description"] = "Host IP or hostname";
                props["address"] = addr;

                json::Value port = json::Value::Object();
                port["type"] = "integer";
                port["description"] = "SSH port (1-65535, default: 22)";
                props["port"] = port;

                json::Value user = json::Value::Object();
                user["type"] = "string";
                user["description"] = "SSH username";
                props["username"] = user;

                json::Value auth = json::Value::Object();
                auth["type"] = "string";
                auth["description"] = "Authentication method: 'password', 'key', or 'agent'";
                props["auth"] = auth;

                json::Value pw = json::Value::Object();
                pw["type"] = "string";
                pw["description"] = "Write-only password (encrypted via OS vault, never returned)";
                props["password"] = pw;

                json::Value cpw = json::Value::Object();
                cpw["type"] = "boolean";
                cpw["description"] = "Clear stored password (for update_host / update_identity)";
                props["clear_password"] = cpw;

                json::Value kp = json::Value::Object();
                kp["type"] = "string";
                kp["description"] = "Private key file path";
                props["key_path"] = kp;

                json::Value pkp = json::Value::Object();
                pkp["type"] = "string";
                pkp["description"] = "Public key file path";
                props["public_key_path"] = pkp;

                json::Value cp = json::Value::Object();
                cp["type"] = "string";
                cp["description"] = "SSH certificate path";
                props["cert_path"] = cp;

                json::Value iid = json::Value::Object();
                iid["type"] = "string";
                iid["description"] = "Keychain identity ID to link with host";
                props["identity_id"] = iid;

                json::Value tgs = json::Value::Object();
                tgs["type"] = "string";
                tgs["description"] = "Comma-separated tags";
                props["tags"] = tgs;

                json::Value jh = json::Value::Object();
                jh["type"] = "string";
                jh["description"] = "Jump/Bastion host (user@host[:port])";
                props["jump_host"] = jh;

                json::Value nt = json::Value::Object();
                nt["type"] = "string";
                nt["description"] = "Notes about this server";
                props["notes"] = nt;

                json::Value pr = json::Value::Object();
                pr["type"] = "boolean";
                pr["description"] = "Mark host as production";
                props["production"] = pr;

                json::Value ac = json::Value::Object();
                ac["type"] = "integer";
                ac["description"] = "Optional RGB accent color (0xRRGGBB)";
                props["accent"] = ac;

                json::Value nm = json::Value::Object();
                nm["type"] = "string";
                nm["description"] = "Identity display name (for add_identity/update_identity)";
                props["name"] = nm;

                json::Value kn = json::Value::Object();
                kn["type"] = "string";
                kn["description"] = "Key filename without path (for generate_key, e.g. 'prod_ed25519')";
                props["key_name"] = kn;

                json::Value alg = json::Value::Object();
                alg["type"] = "string";
                alg["description"] = "Key algorithm for generate_key: 'ed25519' (default), 'rsa4096', 'ecdsa256'";
                props["algorithm"] = alg;

                json::Value cmt = json::Value::Object();
                cmt["type"] = "string";
                cmt["description"] = "Optional comment for generate_key";
                props["comment"] = cmt;

                json::Value pp = json::Value::Object();
                pp["type"] = "string";
                pp["description"] = "Optional write-only passphrase for generate_key";
                props["passphrase"] = pp;

                json::Value ri = json::Value::Object();
                ri["type"] = "boolean";
                ri["description"] = "Automatically register generated key as a keychain identity (default: true)";
                props["register_identity"] = ri;

                json::Value inm = json::Value::Object();
                inm["type"] = "string";
                inm["description"] = "Identity name when register_identity=true";
                props["identity_name"] = inm;

                json::Value hst = json::Value::Object();
                hst["type"] = "string";
                hst["description"] = "Host pattern/address (for remove_known_host)";
                props["host"] = hst;
            }
        }
        schema["properties"] = props;
        json::Value req = json::Value::Array();
        req.push_back("action");
        schema["required"] = req;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // 5. ft_snippet
    {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_snippet";
        tool["description"] = cfg.mcpReadOnly
            ? "Browse and inspect FullTerminal shortcut commands and Kubernetes YAML snippets. Read-only mode: write actions are disabled."
            : "Create, update, list, remove, and export reusable terminal shortcut commands and Kubernetes YAML snippets in FullTerminal.";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value act = json::Value::Object();
            act["type"] = "string";
            act["description"] = cfg.mcpReadOnly
                ? "Action: 'list', 'get'"
                : "Action: 'list', 'get', 'add', 'update', 'remove', 'export_yaml'";
            props["action"] = act;

            json::Value sid = json::Value::Object();
            sid["type"] = "string";
            sid["description"] = "Snippet ID (for get, update, remove, export_yaml)";
            props["id"] = sid;

            json::Value cat = json::Value::Object();
            cat["type"] = "string";
            cat["description"] = "Category (System, Network, Docker, K8s, Service, Git, Security, Custom)";
            props["category"] = cat;

            json::Value srch = json::Value::Object();
            srch["type"] = "string";
            srch["description"] = "Search filter for list";
            props["search"] = srch;

            json::Value ib = json::Value::Object();
            ib["type"] = "boolean";
            ib["description"] = "Include built-in snippets in list (default: true)";
            props["include_builtin"] = ib;

            if (!cfg.mcpReadOnly) {
                json::Value ttl = json::Value::Object();
                ttl["type"] = "string";
                ttl["description"] = "Snippet title (required for add)";
                props["title"] = ttl;

                json::Value cmd = json::Value::Object();
                cmd["type"] = "string";
                cmd["description"] = "Shell command text";
                props["command"] = cmd;

                json::Value dsc = json::Value::Object();
                dsc["type"] = "string";
                dsc["description"] = "Short description";
                props["description"] = dsc;

                json::Value iy = json::Value::Object();
                iy["type"] = "boolean";
                iy["description"] = "True if this is a Kubernetes YAML snippet";
                props["is_yaml"] = iy;

                json::Value yc = json::Value::Object();
                yc["type"] = "string";
                yc["description"] = "YAML manifest content (when is_yaml=true)";
                props["yaml_content"] = yc;
            }
        }
        schema["properties"] = props;
        json::Value req = json::Value::Array();
        req.push_back("action");
        schema["required"] = req;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // 6. ft_k8s
    {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_k8s";
        tool["description"] = cfg.mcpReadOnly
            ? "List Kubernetes manifests, kubeconfigs, contexts, and discovered resources in FullTerminal (kubeconfig secrets redacted). Read-only mode: modifications disabled."
            : "Manage Kubernetes YAML manifests and kubeconfigs in FullTerminal: add/import/remove YAML, switch active kubeconfig/context, push KUBECONFIG to open terminals, and export inventory.";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value act = json::Value::Object();
            act["type"] = "string";
            act["description"] = cfg.mcpReadOnly
                ? "Action: 'list', 'get_yaml'"
                : "Action: 'list', 'get_yaml', 'add_yaml', 'import_file', 'remove_yaml', 'set_active_kubeconfig', 'set_active_context', 'export_inventory', 'push_kubeconfig'";
            props["action"] = act;

            json::Value fn = json::Value::Object();
            fn["type"] = "string";
            fn["description"] = "YAML/kubeconfig filename inside portable_data/k8s (no path separators)";
            props["filename"] = fn;

            if (!cfg.mcpReadOnly) {
                json::Value cnt = json::Value::Object();
                cnt["type"] = "string";
                cnt["description"] = "YAML or kubeconfig content (for add_yaml)";
                props["content"] = cnt;

                json::Value ow = json::Value::Object();
                ow["type"] = "boolean";
                ow["description"] = "Overwrite existing file with same name in add_yaml (default: false)";
                props["overwrite"] = ow;

                json::Value fp = json::Value::Object();
                fp["type"] = "string";
                fp["description"] = "Local file path to import (for import_file)";
                props["file_path"] = fp;

                json::Value idx = json::Value::Object();
                idx["type"] = "integer";
                idx["description"] = "0-based kubeconfig index (optional for set_active_kubeconfig/set_active_context)";
                props["index"] = idx;

                json::Value ctx = json::Value::Object();
                ctx["type"] = "string";
                ctx["description"] = "Existing context name to activate (for set_active_context)";
                props["context"] = ctx;

                json::Value oa = json::Value::Object();
                oa["type"] = "boolean";
                oa["description"] = "Push KUBECONFIG only to active tab (for push_kubeconfig)";
                props["only_active_tab"] = oa;

                json::Value oi = json::Value::Object();
                oi["type"] = "boolean";
                oi["description"] = "Push KUBECONFIG only to idle shell prompts (for push_kubeconfig)";
                props["only_idle_prompt"] = oi;
            }
        }
        schema["properties"] = props;
        json::Value req = json::Value::Array();
        req.push_back("action");
        schema["required"] = req;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // 7. ft_tunnel
    {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_tunnel";
        tool["description"] = cfg.mcpReadOnly
            ? "List configured SSH port-forwarding tunnels and live status. Read-only mode: add/remove/start/stop are disabled."
            : "Manage SSH port-forwarding tunnels (-L local, -R remote, -D dynamic SOCKS5) in FullTerminal: list, add, remove, start, stop.";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value act = json::Value::Object();
            act["type"] = "string";
            act["description"] = cfg.mcpReadOnly
                ? "Action: 'list'"
                : "Action: 'list', 'add', 'remove', 'start', 'stop'";
            props["action"] = act;

            if (!cfg.mcpReadOnly) {
                json::Value tid = json::Value::Object();
                tid["type"] = "string";
                tid["description"] = "Tunnel ID (for remove, start, stop)";
                props["id"] = tid;

                json::Value nm = json::Value::Object();
                nm["type"] = "string";
                nm["description"] = "Tunnel display name (for add)";
                props["name"] = nm;

                json::Value hst = json::Value::Object();
                hst["type"] = "string";
                hst["description"] = "Target SSH host ID, label, or address from vault (for add)";
                props["host"] = hst;

                json::Value tp = json::Value::Object();
                tp["type"] = "string";
                tp["description"] = "Tunnel type: 'local' (-L, default), 'remote' (-R), or 'dynamic' (-D SOCKS5)";
                props["type"] = tp;

                json::Value lp = json::Value::Object();
                lp["type"] = "integer";
                lp["description"] = "Local port (1-65535)";
                props["local_port"] = lp;

                json::Value rh = json::Value::Object();
                rh["type"] = "string";
                rh["description"] = "Remote target host (default: 'localhost')";
                props["remote_host"] = rh;

                json::Value rp = json::Value::Object();
                rp["type"] = "integer";
                rp["description"] = "Remote target port (1-65535, default: 80)";
                props["remote_port"] = rp;

                json::Value ast = json::Value::Object();
                ast["type"] = "boolean";
                ast["description"] = "Auto-start flag (default: false)";
                props["auto_start"] = ast;
            }
        }
        schema["properties"] = props;
        json::Value req = json::Value::Array();
        req.push_back("action");
        schema["required"] = req;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // 8. ft_db
    {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_db";
        tool["description"] = cfg.mcpReadOnly
            ? "Inspect FullTerminal database connection profiles, test connectivity, and browse database schemas/tables (passwords never returned). Read-only mode: profile changes and queries disabled."
            : "Manage FullTerminal native database profiles (SQLite, PostgreSQL, MySQL, SQL Server, ODBC), inspect tables/columns, and execute SQL queries.";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value act = json::Value::Object();
            act["type"] = "string";
            act["description"] = cfg.mcpReadOnly
                ? "Action: 'list_profiles', 'test_connection', 'list_tables', 'describe_table'"
                : "Action: 'list_profiles', 'test_connection', 'list_tables', 'describe_table', 'add_profile', 'update_profile', 'remove_profile', 'query'";
            props["action"] = act;

            json::Value pid = json::Value::Object();
            pid["type"] = "string";
            pid["description"] = "Database profile ID or name";
            props["id"] = pid;

            json::Value tbl = json::Value::Object();
            tbl["type"] = "string";
            tbl["description"] = "Table name (for describe_table)";
            props["table"] = tbl;

            json::Value sch = json::Value::Object();
            sch["type"] = "string";
            sch["description"] = "Optional schema name (for describe_table)";
            props["schema"] = sch;

            json::Value cat = json::Value::Object();
            cat["type"] = "string";
            cat["description"] = "Optional catalog/database name (for describe_table)";
            props["catalog"] = cat;

            json::Value flt = json::Value::Object();
            flt["type"] = "string";
            flt["description"] = "Optional substring filter (for list_tables)";
            props["filter"] = flt;

            if (!cfg.mcpReadOnly) {
                json::Value nm = json::Value::Object();
                nm["type"] = "string";
                nm["description"] = "Profile display name (for add_profile/update_profile)";
                props["name"] = nm;

                json::Value eng = json::Value::Object();
                eng["type"] = "string";
                eng["description"] = "Engine: 'sqlite', 'postgresql', 'mysql', 'sqlserver', 'oracle', 'odbc'";
                props["engine"] = eng;

                json::Value hst = json::Value::Object();
                hst["type"] = "string";
                hst["description"] = "Database host (default: 'localhost')";
                props["host"] = hst;

                json::Value prt = json::Value::Object();
                prt["type"] = "integer";
                prt["description"] = "Database port (defaults by engine: PG 5432, MySQL 3306, SQLServer 1433)";
                props["port"] = prt;

                json::Value dbn = json::Value::Object();
                dbn["type"] = "string";
                dbn["description"] = "Database name or SQLite file path";
                props["database"] = dbn;

                json::Value usr = json::Value::Object();
                usr["type"] = "string";
                usr["description"] = "Database username";
                props["user"] = usr;

                json::Value pw = json::Value::Object();
                pw["type"] = "string";
                pw["description"] = "Write-only database password (DPAPI encrypted, never returned)";
                props["password"] = pw;

                json::Value cpw = json::Value::Object();
                cpw["type"] = "boolean";
                cpw["description"] = "Clear stored password (for update_profile)";
                props["clear_password"] = cpw;

                json::Value ro = json::Value::Object();
                ro["type"] = "boolean";
                ro["description"] = "Mark database connection as read-only";
                props["read_only"] = ro;

                json::Value tls = json::Value::Object();
                tls["type"] = "string";
                tls["description"] = "TLS mode: 'auto' (default), 'disabled', 'require', 'verify_ca'";
                props["tls"] = tls;

                json::Value caf = json::Value::Object();
                caf["type"] = "string";
                caf["description"] = "CA certificate file path (for tls='verify_ca')";
                props["ca_file"] = caf;

                json::Value drv = json::Value::Object();
                drv["type"] = "string";
                drv["description"] = "ODBC driver name";
                props["driver"] = drv;

                json::Value dsn = json::Value::Object();
                dsn["type"] = "string";
                dsn["description"] = "ODBC DSN name";
                props["dsn"] = dsn;

                json::Value intg = json::Value::Object();
                intg["type"] = "boolean";
                intg["description"] = "Use Windows integrated authentication (ODBC/SQL Server)";
                props["integrated"] = intg;

                json::Value sql = json::Value::Object();
                sql["type"] = "string";
                sql["description"] = "SQL statement(s) to execute (for query)";
                props["sql"] = sql;

                json::Value rl = json::Value::Object();
                rl["type"] = "integer";
                rl["description"] = "Max rows to return for query (default: 100, max: 1000)";
                props["row_limit"] = rl;
            }
        }
        schema["properties"] = props;
        json::Value req = json::Value::Array();
        req.push_back("action");
        schema["required"] = req;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // 9. ft_workspace
    if (!cfg.mcpReadOnly) {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_workspace";
        tool["description"] = "Open new GUI tabs (shell, SSH, SFTP, Kubernetes, Database), focus a pane, or navigate FullTerminal GUI screens.";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value act = json::Value::Object();
            act["type"] = "string";
            act["description"] = "Action: 'open_tab', 'focus_pane', 'navigate'";
            props["action"] = act;

            json::Value knd = json::Value::Object();
            knd["type"] = "string";
            knd["description"] = "Tab kind for open_tab: 'shell', 'ssh', 'sftp', 'k8s', 'database'";
            props["kind"] = knd;

            json::Value hst = json::Value::Object();
            hst["type"] = "string";
            hst["description"] = "SSH host ID, label, or address (for open_tab kind='ssh'/'sftp')";
            props["host"] = hst;

            json::Value prf = json::Value::Object();
            prf["type"] = "string";
            prf["description"] = "Database profile ID or name (for open_tab kind='database')";
            props["profile"] = prf;

            json::Value sys = json::Value::Object();
            sys["type"] = "string";
            sys["description"] = "Local shell profile or wsl:<distro> (for open_tab kind='shell')";
            props["system"] = sys;

            json::Value cmd = json::Value::Object();
            cmd["type"] = "string";
            cmd["description"] = "Optional initial command (for open_tab kind='shell')";
            props["command"] = cmd;

            json::Value tid = json::Value::Object();
            tid["type"] = "integer";
            tid["description"] = "Target tab index (for focus_pane)";
            props["tab_id"] = tid;

            json::Value pid = json::Value::Object();
            pid["type"] = "integer";
            pid["description"] = "Target pane ID (for focus_pane)";
            props["pane_id"] = pid;

            json::Value vw = json::Value::Object();
            vw["type"] = "string";
            vw["description"] = "Screen for navigate: 'terminal', 'hosts', 'sftp', 'identities', 'tunnels', 'snippets', 'known_hosts', 'logs', 'settings', 'databases'";
            props["view"] = vw;

            json::Value tst = json::Value::Object();
            tst["type"] = "string";
            tst["description"] = "Optional toast notification message (for navigate)";
            props["toast"] = tst;
        }
        schema["properties"] = props;
        json::Value req = json::Value::Array();
        req.push_back("action");
        schema["required"] = req;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // 5. ft_pane_list
    {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_pane_list";
        tool["description"] = "List all visual tabs and split panes in the running FullTerminal GUI window, including active focus, titles, and live AI agent detection states (blocked/working/idle).";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        schema["properties"] = props;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // 6. ft_pane_split
    if (ExecAllowed(cfg)) {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_pane_split";
        tool["description"] = "Split the active or specified terminal tab in FullTerminal GUI into a new pane (vertical or horizontal), optionally launching a specific system/shell and executing an initial command.";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value dir = json::Value::Object();
            dir["type"] = "string";
            dir["description"] = "Split direction: 'vertical' (side-by-side) or 'horizontal' (top-and-bottom). Default: 'vertical'";
            props["direction"] = dir;

            json::Value sys = json::Value::Object();
            sys["type"] = "string";
            sys["description"] = "Target system ID from ft_systems (e.g. 'local', 'cmd', 'pwsh', 'wsl:Ubuntu-24.04', 'docker:container', or SSH host ID). Default: active pane profile";
            props["system"] = sys;

            json::Value cmd = json::Value::Object();
            cmd["type"] = "string";
            cmd["description"] = "Optional initial shell command to execute immediately inside the new pane";
            props["command"] = cmd;

            json::Value tid = json::Value::Object();
            tid["type"] = "integer";
            tid["description"] = "Target tab index (default: active tab)";
            props["tab_id"] = tid;
        }
        schema["properties"] = props;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // 7. ft_pane_prompt
    if (ExecAllowed(cfg)) {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_pane_prompt";
        tool["description"] = "Send input text, commands, or keystrokes to a specific terminal pane's PTY in FullTerminal GUI (like typing directly into the shell).";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value in = json::Value::Object();
            in["type"] = "string";
            in["description"] = "Command or input text to send to the terminal pane";
            props["input"] = in;

            json::Value pid = json::Value::Object();
            pid["type"] = "integer";
            pid["description"] = "Target pane ID (default: focused pane)";
            props["pane_id"] = pid;

            json::Value tid = json::Value::Object();
            tid["type"] = "integer";
            tid["description"] = "Target tab index (default: active tab)";
            props["tab_id"] = tid;

            json::Value anl = json::Value::Object();
            anl["type"] = "boolean";
            anl["description"] = "Whether to append a newline ('\\n') to input if not already ending in newline (default: true)";
            props["append_newline"] = anl;
        }
        schema["properties"] = props;
        json::Value reqArr = json::Value::Array();
        reqArr.push_back("input");
        schema["required"] = reqArr;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // 8. ft_pane_read
    {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_pane_read";
        tool["description"] = "Read the visible screen text and live AI agent detection status (idle, working, blocked on approval/question) from a terminal pane in FullTerminal GUI.";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value pid = json::Value::Object();
            pid["type"] = "integer";
            pid["description"] = "Target pane ID (default: focused pane)";
            props["pane_id"] = pid;

            json::Value tid = json::Value::Object();
            tid["type"] = "integer";
            tid["description"] = "Target tab index (default: active tab)";
            props["tab_id"] = tid;

            json::Value tl = json::Value::Object();
            tl["type"] = "integer";
            tl["description"] = "Number of tail lines to read from the bottom of the screen (default: 25, max: 500)";
            props["tail_lines"] = tl;
        }
        schema["properties"] = props;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // 9. ft_pane_wait
    {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_pane_wait";
        tool["description"] = "Wait for a terminal pane in FullTerminal GUI to enter a specific state (blocked on prompt/approval, idle/finished, working, or exited) with a timeout.";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value pid = json::Value::Object();
            pid["type"] = "integer";
            pid["description"] = "Target pane ID (default: focused pane)";
            props["pane_id"] = pid;

            json::Value tid = json::Value::Object();
            tid["type"] = "integer";
            tid["description"] = "Target tab index (default: active tab)";
            props["tab_id"] = tid;

            json::Value ts = json::Value::Object();
            ts["type"] = "string";
            ts["description"] = "Target state to wait for: 'idle' (done/waiting at prompt), 'blocked' (waiting for user permission/question), 'working', 'exited', 'any_agent'. Default: 'idle'";
            props["target_state"] = ts;

            json::Value to = json::Value::Object();
            to["type"] = "integer";
            to["description"] = "Timeout in milliseconds (default: 30000, max: 300000)";
            props["timeout_ms"] = to;

            json::Value pi = json::Value::Object();
            pi["type"] = "integer";
            pi["description"] = "Polling interval in milliseconds (default: 250, min: 50)";
            props["poll_interval_ms"] = pi;
        }
        schema["properties"] = props;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // 10. ft_swarm_spawn
    {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_swarm_spawn";
        tool["description"] = "Spawn a multi-agent swarm workspace layout in FullTerminal GUI (e.g. AI pair programming with agent + test runner + diff viewer, dual-agent code review, or devops 2x2 quad grid).";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value ps = json::Value::Object();
            ps["type"] = "string";
            ps["description"] = "Preset layout: 'pair_programming' (3 panes: agent + test + git), 'dual_agent' (2 panes: left/right), 'quad_grid' (4 panes: 2x2 grid), or 'triage' (3 panes: top + 2 bottom). Default: 'pair_programming'";
            props["preset"] = ps;

            json::Value cwd = json::Value::Object();
            cwd["type"] = "string";
            cwd["description"] = "Working directory path for spawned panels";
            props["cwd"] = cwd;

            json::Value cmds = json::Value::Object();
            cmds["type"] = "array";
            cmds["description"] = "Initial shell commands to launch in each pane sequentially (e.g. ['claude', 'npm test', 'git status'])";
            props["commands"] = cmds;
        }
        schema["properties"] = props;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    // 11. ft_session_record
    {
        json::Value tool = json::Value::Object();
        tool["name"] = "ft_session_record";
        tool["description"] = "Control enterprise session recording and compliance audit logs (.ftrec binary and .cast Asciinema formats).";
        json::Value schema = json::Value::Object();
        schema["type"] = "object";
        json::Value props = json::Value::Object();
        {
            json::Value act = json::Value::Object();
            act["type"] = "string";
            act["description"] = "Recording action: 'start' (begin recording), 'stop' (end recording and save files), 'status' (query current recording state), or 'toggle'";
            props["action"] = act;

            json::Value fp = json::Value::Object();
            fp["type"] = "string";
            fp["description"] = "Optional custom destination file path (e.g. 'audit_session.ftrec')";
            props["file_path"] = fp;
        }
        schema["properties"] = props;
        tool["inputSchema"] = schema;
        tools.push_back(tool);
    }

    return tools;
}

// ---------------------------------------------------------------- yardimcilar

struct ToolResult {
    std::string text;
    bool isError = false;
};

// Denetim izi satiri. detail'e dosya icerigi ya da sir asla konmaz.
struct AuditRec {
    std::string action;
    std::string system;
    std::string detail;
    bool denied = false;
    bool hasExit = false;
    int exitCode = 0;
};

ToolResult Fail(std::string msg) { return { std::move(msg), true }; }

ToolResult Deny(AuditRec& a, std::string msg) {
    a.denied = true;
    return { std::move(msg), true };
}

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string Trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

bool StartsWith(const std::string& s, const char* prefix) { return s.rfind(prefix, 0) == 0; }

// UTF-8 dizisini bolmeden kisaltir.
std::string Clip(const std::string& s, size_t maxBytes) {
    if (s.size() <= maxBytes) return s;
    size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    return s.substr(0, cut) + "...";
}

// Arac argumanina donusen adlar: '-' ile baslayan deger ssh/docker/kubectl/wsl'e secenek
// olarak sizar (orn. -oProxyCommand=...), bosluk/tirnak argumani boler.
bool SafeToken(const std::string& s) {
    if (s.empty() || s[0] == '-') return false;
    for (unsigned char c : s) {
        if (c <= 0x20 || c == 0x7F || c == '"' || c == '\'') return false;
    }
    return true;
}

bool Invalid(std::string& err, const std::string& what, const std::string& v) {
    err = "Gecersiz " + what + " '" + v + "': '-' ile baslayamaz, bosluk/tirnak iceremez.";
    return false;
}

// Onay kutusunda gosterilecek metin. Bidi/kontrol karakterleri metni gorsel olarak yeniden
// siralayip zararli kismi gizleyebilir; gorunur '?' olur. Satir siniri: kutu ekrandan tasmasin.
std::wstring ApprovalText(const std::string& s, size_t maxBytes, bool& cut) {
    constexpr int kMaxLines = 30;
    std::wstring out;
    int lines = 1;
    cut = s.size() > maxBytes;
    for (wchar_t ch : Utf8ToWide(Clip(s, maxBytes))) {
        if (ch == L'\r') continue;
        if (ch == L'\n' && ++lines > kMaxLines) {
            cut = true;
            out += L"\n...";
            break;
        }
        const bool hidden = (ch < 0x20 && ch != L'\n' && ch != L'\t') || ch == 0x7F ||
                            (ch >= 0x200B && ch <= 0x200F) || (ch >= 0x202A && ch <= 0x202E) ||
                            (ch >= 0x2066 && ch <= 0x2069) || ch == 0xFEFF;
        out += hidden ? L'?' : ch;
    }
    return out;
}

// Kullaniciya sorar. Sunucu tek thread'li oldugundan modal kutu cagriyi yanit gelene kadar bekletir.
bool AskApproval(const std::string& tool, const std::string& system, const std::string& what) {
    bool sysCut = false, cut = false;
    const std::wstring sys = ApprovalText(system.empty() ? "-" : system, 200, sysCut);
    const std::wstring body = ApprovalText(what, 1500, cut);
    // Uzun bir komutun sonu kutuda gorunmez; uyari en ustte ki bos satirlarla asagi itilemesin
    const std::wstring warn = cut
        ? L"UYARI: Icerik uzun (" + std::to_wstring(what.size()) +
          L" bayt); asagida yalniz bas kismi gorunuyor. Tamamini gormeden onaylamayin.\n\n"
        : L"";
    const std::wstring text =
        L"Bir MCP istemcisi (yapay zeka ajani) su islemi yapmak istiyor:\n\n" + warn +
        L"Arac:  " + Utf8ToWide(tool) + L"\n"
        L"Sistem:  " + sys + L"\n\n" + body +
        L"\n\nIzin veriyor musunuz?";
    // Linux: Platform.h MessageBoxW -> X11 kutusu (LinuxNative); ekran yoksa guvenli "Hayir".
    return MessageBoxW(nullptr, text.c_str(), L"FullTerminal MCP - Onay",
                       MB_YESNO | MB_ICONWARNING | MB_TOPMOST | MB_SETFOREGROUND | MB_DEFBUTTON2) == IDYES;
}

std::string OneLine(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        out += (u < 0x20 || u == 0x7F) ? ' ' : c;
    }
    return Clip(out, 500);
}

std::string SingleLineField(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (c == '\r' || c == '\n' || c == '\t') out += ' ';
        else if (u >= 0x20 && u != 0x7F) out += c;
    }
    return Trim(out);
}

bool SyncGuiAfterWrite(const std::string& scope, const std::string& toast = "") {
    json::Value req = json::Value::Object();
    req["action"] = "sync";
    req["scope"] = scope;
    if (!toast.empty()) req["toast"] = toast;
    json::Value resp;
    std::string err;
    return McpBridge::CallGuiIfRunning(req, resp, err) && resp["success"].as_bool();
}

bool ParseAuthKind(const std::string& s, AuthKind& out) {
    const std::string low = Lower(Trim(s));
    if (low == "password" || low == "pass") { out = AuthKind::Password; return true; }
    if (low == "key" || low == "publickey") { out = AuthKind::Key; return true; }
    if (low == "agent" || low == "ssh-agent") { out = AuthKind::Agent; return true; }
    return false;
}

const char* AuthKindName(AuthKind k) {
    switch (k) {
        case AuthKind::Password: return "password";
        case AuthKind::Key:      return "key";
        case AuthKind::Agent:    return "agent";
        default:                 return "password";
    }
}

std::string SafeKeyDisplay(const std::wstring& keyPath) {
    if (keyPath.empty()) return "";
    if (keyPath.find(L"-----BEGIN") != std::wstring::npos || keyPath.find(L'\n') != std::wstring::npos) {
        return "(inline private key stored)";
    }
    return WideToUtf8(keyPath);
}

bool SafeFileBasename(const std::string& s) {
    if (s.empty() || s.size() > 128 || s[0] == '.' || s.find("..") != std::string::npos) return false;
    for (unsigned char c : s) {
        if (c < 0x20 || c == 0x7F || c == '/' || c == '\\' || c == ':' ||
            c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            return false;
        }
    }
    return true;
}

bool SafeKeyFilename(const std::string& s) {
    if (s.empty() || s.size() > 64 || s[0] == '.' || s[0] == '-' || s.find("..") != std::string::npos) {
        return false;
    }
    for (unsigned char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool SafeQuotedInput(const std::string& s) {
    for (unsigned char c : s) {
        if (c < 0x20 || c == 0x7F || c == '"' || c == '\\') return false;
    }
    return true;
}

// Her tools/call icin bir satir: UTC zaman, arac, sistem, izin, cikis kodu, komut/yol.
void WriteAudit(const Settings& cfg, const std::string& tool, const AuditRec& a) {
    if (!cfg.mcpAudit) return;
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm gm{};
#if defined(_WIN32)
    gmtime_s(&gm, &tt);
#else
    gmtime_r(&tt, &gm);
#endif
    char ts[40];
    snprintf(ts, sizeof(ts), "%04u-%02u-%02uT%02u:%02u:%02uZ",
             gm.tm_year + 1900, gm.tm_mon + 1, gm.tm_mday, gm.tm_hour, gm.tm_min, gm.tm_sec);
    std::string line = std::string(ts) + "\t" + OneLine(tool) + (a.action.empty() ? "" : ":" + OneLine(a.action));
    line += "\tsystem=" + (a.system.empty() ? std::string("-") : OneLine(a.system));
    line += a.denied ? "\tdenied" : "\tallowed";
    line += "\texit=" + (a.hasExit ? std::to_string(a.exitCode) : std::string("-"));
    line += "\t" + OneLine(a.detail) + "\n";

    std::filesystem::path p = std::filesystem::path(DataDir()) / "mcp-audit.log";
    std::error_code ec;
    if (std::filesystem::exists(p, ec) && std::filesystem::file_size(p, ec) > 5u * 1024 * 1024) {
        std::filesystem::rename(p, std::filesystem::path(DataDir()) / "mcp-audit.log.1", ec);
    }
    std::ofstream out{p, std::ios::app};
    if (out.is_open()) {
        out << line;
    }
}

// ------------------------------------------------------ system kimligi cozumu

// ssh.exe komutuna BatchMode ekler: parola/anahtar parolasi sorulamaz, uzak taraf stdin
// beklemesin; ConnectTimeout: kara delik host'ta arac zaman asimindan once hata versin.
bool SshTargetFromHost(const Inventory& inv, const Host& h, ExecTarget& t, std::string& err) {
    std::wstring werr;
    std::wstring cmd = inv.BuildSshCommand(h, &werr);
    if (cmd.empty()) {
        err = "'" + WideToUtf8(h.Display()) + "' icin ssh komutu olusturulamadi: " +
              (werr.empty() ? std::string("adres, kullanici ya da atlama sunucusu gecersiz.") : WideToUtf8(werr));
        return false;
    }
    // Hedef her zaman "-- <adres>" ile biter; adres bosluk iceremedigi icin son " -- " ayractir.
    const size_t sep = cmd.rfind(L" -- ");
    if (sep == std::wstring::npos) {
        err = "ssh komutu beklenen bicimde degil.";
        return false;
    }
    cmd.insert(sep, L" -o BatchMode=yes -o StrictHostKeyChecking=accept-new -o ConnectTimeout=10");
    t.kind = TargetKind::Ssh;
    t.sshPrefix = cmd;
    return true;
}

bool RawSshTarget(const std::string& dest, ExecTarget& t, std::string& err) {
    const size_t at = dest.rfind('@');
    Host h;
    h.address = Utf8ToWide(at == std::string::npos ? dest : dest.substr(at + 1));
    h.username = at == std::string::npos ? L"" : Utf8ToWide(dest.substr(0, at));
    if (!SafeToken(WideToUtf8(h.address))) return Invalid(err, "ssh hedefi", dest);
    if (!h.username.empty() && !SafeToken(WideToUtf8(h.username))) return Invalid(err, "ssh kullanicisi", dest);
    Inventory inv;
    return SshTargetFromHost(inv, h, t, err);
}

// ft_systems'in listeledigi kimligi (ya da yolu/adi) calistirilabilir hedefe cevirir.
// Bilinmeyen kimlik artik sessizce "ssh <kimlik>" olarak denenmez.
bool ResolveSystem(const std::string& systemId, const Settings& cfg, ExecTarget& t, std::string& err) {
    std::string id = Trim(systemId);
    if (id.empty()) id = "local";
    t = ExecTarget{};
    t.id = id;

    // ft_systems PATH sutunu da kabul edilir
    std::string low = Lower(id);
    if (StartsWith(low, "/local/wsl/")) id = "wsl:" + id.substr(11);
    else if (StartsWith(low, "/local/docker/")) id = "docker:" + id.substr(14);
    else if (StartsWith(low, "/k8s/")) id = "k8s:" + id.substr(5);
    else if (StartsWith(low, "/local/")) id = id.substr(7);
    low = Lower(id);

    if (low == "local") {
        t.kind = TargetKind::PowerShell;
        return true;
    }

    if (StartsWith(low, "wsl:") || StartsWith(low, "wsl/") || StartsWith(low, "wsl_")) {
        const std::string distro = id.substr(4);
        if (!SafeToken(distro)) return Invalid(err, "WSL dagitimi", distro);
        t.kind = TargetKind::Wsl;
        t.name = Utf8ToWide(distro);
        t.env.emplace_back(L"WSL_UTF8", L"1"); // wsl.exe kendi hatalarini UTF-16 yerine UTF-8 yazsin
        return true;
    }

    if (StartsWith(low, "docker:") || StartsWith(low, "docker/")) {
        const std::string name = id.substr(7);
        if (!SafeToken(name)) return Invalid(err, "container adi", name);
        t.kind = TargetKind::Docker;
        t.name = Utf8ToWide(name);
        return true;
    }

    if (StartsWith(low, "k8s:") || StartsWith(low, "k8s/")) {
        // ft_systems bicimi: Pod icin k8s:<ns>/<ad>, is yukleri icin k8s:<ns>/<tur>/<ad>
        // (PATH: /k8s/<ns>/<tur>/<ad>). "ns/ad"i kubectl TUR/AD sanardi.
        const std::string rest = id.substr(4);
        std::vector<std::string> parts;
        for (size_t b = 0;;) {
            const size_t e = rest.find('/', b);
            parts.push_back(rest.substr(b, e == std::string::npos ? std::string::npos : e - b));
            if (e == std::string::npos) break;
            b = e + 1;
        }
        if (parts.size() > 3) return Invalid(err, "Kubernetes kaynagi", rest);
        std::string ns = parts.size() >= 2 ? parts[0] : "";
        const std::string kindTok = parts.size() == 3 ? Lower(parts[1]) : "";
        const std::string name = parts.back();
        if ((!ns.empty() && !SafeToken(ns)) || !SafeToken(name)) {
            return Invalid(err, "Kubernetes kaynagi", rest);
        }
        static const struct { const char* tok; const char* kind; } kKinds[] = {
            { "pod", "Pod" }, { "po", "Pod" }, { "pods", "Pod" },
            { "deploy", "Deployment" }, { "deployment", "Deployment" }, { "deployments", "Deployment" },
            { "sts", "StatefulSet" }, { "statefulset", "StatefulSet" }, { "statefulsets", "StatefulSet" },
            { "ds", "DaemonSet" }, { "daemonset", "DaemonSet" }, { "daemonsets", "DaemonSet" },
            { "rs", "ReplicaSet" }, { "replicaset", "ReplicaSet" }, { "replicasets", "ReplicaSet" },
            { "job", "Job" }, { "jobs", "Job" },
        };
        std::string kind;
        if (!kindTok.empty()) {
            for (const auto& k : kKinds) {
                if (kindTok == k.tok) { kind = k.kind; break; }
            }
            if (kind.empty()) {
                err = "Bilinmeyen Kubernetes turu '" + parts[1] + "' (pod, deploy, sts, ds, rs, job).";
                return false;
            }
        }
        K8sManager::Instance().Rescan(DataDir());
        // Tur verilmediyse YAML'dan bulunur: ayni adli kaynaklarda Pod, sonra exec'e uygun is yuku
        // (ft_systems'teki k8s:<ns>/<ad> Pod'dur). YAML'da yoksa kumede canli bir Pod varsayilir.
        const K8sResource* match = nullptr;
        int best = -1;
        for (const auto& r : K8sManager::Instance().Resources()) {
            if (r.name != name || (!ns.empty() && r.ns != ns) || (!kind.empty() && r.kind != kind)) continue;
            const int score = r.kind == "Pod" ? 2 : (K8sManager::IsExecKind(r.kind) ? 1 : 0);
            if (score > best) { best = score; match = &r; }
        }
        if (match) {
            if (kind.empty()) kind = match->kind;
            if (ns.empty()) ns = match->ns;
        }
        if (kind.empty()) kind = "Pod";
        std::string ref;
        if (kind == "Pod") ref = name;
        else if (kind == "Deployment") ref = "deploy/" + name;
        else if (kind == "StatefulSet") ref = "sts/" + name;
        else if (kind == "DaemonSet") ref = "ds/" + name;
        else if (kind == "ReplicaSet") ref = "rs/" + name;
        else if (kind == "Job") ref = "job/" + name;
        else {
            err = "'" + id + "' bir " + kind + " kaynagi; kubectl exec yalniz Pod, Deployment, StatefulSet, "
                  "DaemonSet, ReplicaSet ve Job icin calisir.";
            return false;
        }
        t.kind = TargetKind::K8s;
        t.ns = Utf8ToWide(ns);
        t.name = Utf8ToWide(ref);
        // Uygulamaya eklenen kubeconfig'ler kubectl'e de verilir (yeni terminallerle ayni kural)
        if (cfg.k8sAutoEnv) t.env = K8sManager::Instance().TerminalEnv(false);
        return true;
    }

    if (StartsWith(low, "ssh:")) return RawSshTarget(id.substr(4), t, err);

    // Yerel kabuk profilleri (ft_systems: powershell, pwsh, cmd, gitbash, msys2, nu)
    for (const auto& p : DiscoverShellProfiles()) {
        if (Lower(WideToUtf8(p.id)) != low) continue;
        switch (p.kind) {
            case ProfileKind::PowerShell:
            case ProfileKind::Pwsh:
                t.kind = TargetKind::PowerShell;
                t.exe = p.exe;
                break;
            case ProfileKind::Cmd:
                t.kind = TargetKind::Cmd;
                t.exe = p.exe;
                break;
            case ProfileKind::GitBash:
            case ProfileKind::Msys2:
                t.kind = TargetKind::LocalShell;
                t.exe = p.exe;
                t.shellFlag = L"-lc";
                t.env = p.env;
                // MSYS2 giris profili aksi halde $HOME'a gecer; komut istemcinin dizininde kosmali
                t.env.emplace_back(L"CHERE_INVOKING", L"1");
                break;
            case ProfileKind::Nushell:
                t.kind = TargetKind::LocalShell;
                t.exe = p.exe;
                t.shellFlag = L"-c";
                break;
            case ProfileKind::Wsl:
                t.kind = TargetKind::Wsl;
                t.name = p.wslDistro;
                t.env.emplace_back(L"WSL_UTF8", L"1");
                return true;
            default:
                err = "'" + id + "' ozel bir profil; ft_exec/ft_fs bunu desteklemiyor.";
                return false;
        }
        if (t.exe.empty()) {
            err = "'" + id + "' kabugunun exe'si bulunamadi.";
            return false;
        }
        return true;
    }
    if (low == "powershell") { t.kind = TargetKind::PowerShell; return true; }
    if (low == "cmd") { t.kind = TargetKind::Cmd; return true; }
    if (low == "pwsh") {
        err = "pwsh (PowerShell 7) kurulu degil; 'local' ya da 'powershell' kullanin.";
        return false;
    }

    // Envanterdeki SSH host'lari: kimlik, etiket, adres, user@adres ya da /ssh/... yolu
    Inventory inv;
    inv.Load(DataDir());
    const std::wstring wid = Utf8ToWide(id);
    const Host* host = inv.FindHost(wid);
    if (!host) {
        for (const auto& h : inv.hosts()) {
            const std::wstring grp = h.group.empty() ? L"" : h.group + L"/";
            const std::wstring path = L"/ssh/" + grp + h.Display();
            if (_wcsicmp(h.Display().c_str(), wid.c_str()) == 0 ||
                _wcsicmp(h.address.c_str(), wid.c_str()) == 0 ||
                _wcsicmp(h.Target().c_str(), wid.c_str()) == 0 ||
                _wcsicmp(path.c_str(), wid.c_str()) == 0) {
                host = &h;
                break;
            }
        }
    }
    if (host) return SshTargetFromHost(inv, *host, t, err);

    // Envanterde olmayan user@host dogrudan ssh ile denenir
    if (id.find('@') != std::string::npos) return RawSshTarget(id, t, err);

    err = "Bilinmeyen sistem '" + id + "'. Gecerli kimlikler icin ft_systems kullanin "
          "(ya da envanter disi bir host icin 'ssh:kullanici@host').";
    return false;
}

// ------------------------------------------------------------------ araclar

ToolResult HandleFtSystems(const json::Value& args, AuditRec& a) {
    std::string filter = args["filter"].as_string();
    std::string typeFilter = args["type"].as_string();
    a.detail = "filter=" + filter + " type=" + typeFilter;

    K8sManager::Instance().Rescan(DataDir());
    Inventory inv;
    inv.Load(DataDir());
    auto nodes = inv.BuildNodeTree();

    filter = Lower(filter);
    typeFilter = Lower(typeFilter);

    struct Row { std::string id, type, status, path, target; };
    std::vector<Row> rows;
    for (const auto& n : nodes) {
        std::string typeStr;
        switch (n.type) {
            case NodeType::Local: typeStr = "local"; break;
            case NodeType::Wsl: typeStr = "wsl"; break;
            case NodeType::SshHost: typeStr = "ssh"; break;
            case NodeType::DockerContainer: typeStr = "docker"; break;
            case NodeType::K8sPod: typeStr = "k8s"; break;
            default: typeStr = "custom"; break;
        }

        if (!typeFilter.empty() && typeFilter != "all" && typeStr != typeFilter) {
            continue;
        }

        if (!filter.empty()) {
            if (Lower(n.id).find(filter) == std::string::npos &&
                Lower(n.name).find(filter) == std::string::npos &&
                Lower(n.path).find(filter) == std::string::npos) {
                continue;
            }
        }
        rows.push_back({ n.id, typeStr, n.status, n.path, n.target });
    }

    // Sutunlar icerige gore genisler: 24 karakterlik host kimlikleri TYPE sutununa yapismasin
    size_t idW = 22, statusW = 12, pathW = 32;
    for (const auto& r : rows) {
        idW = std::max(idW, r.id.size() + 2);
        statusW = std::max(statusW, r.status.size() + 2);
        pathW = std::max(pathW, r.path.size() + 2);
    }

    std::ostringstream oss;
    oss << std::left << std::setw(static_cast<int>(idW)) << "ID"
        << std::setw(10) << "TYPE"
        << std::setw(static_cast<int>(statusW)) << "STATUS"
        << std::setw(static_cast<int>(pathW)) << "PATH"
        << "TARGET\n";
    oss << std::string(idW + 10 + statusW + pathW + 6, '-') << "\n";
    for (const auto& r : rows) {
        oss << std::left << std::setw(static_cast<int>(idW)) << r.id
            << std::setw(10) << r.type
            << std::setw(static_cast<int>(statusW)) << r.status
            << std::setw(static_cast<int>(pathW)) << r.path
            << r.target << "\n";
    }
    if (rows.empty()) {
        oss << "(No matching systems found)\n";
    }
    return { oss.str(), false };
}

ToolResult HandleFtExec(const json::Value& args, const Settings& cfg, AuditRec& a) {
    const std::string system = args["system"].as_string("local");
    const std::string command = args["command"].as_string();
    int64_t timeout = args["timeout_ms"].as_int(15000);
    if (timeout <= 0) timeout = 15000;
    timeout = std::min<int64_t>(timeout, 600000);
    const int64_t maxLines = std::clamp<int64_t>(args["max_lines"].as_int(50), 1, 5000);
    a.system = system;
    a.detail = "cmd=" + command;

    if (command.empty()) {
        return Fail("Error: 'command' parameter is required.");
    }
    if (!ExecAllowed(cfg)) {
        return Deny(a, cfg.mcpReadOnly
            ? "ft_exec salt okunur modda kapali (Ayarlar > MCP > Salt okunur mod)."
            : "ft_exec izni kapali (Ayarlar > MCP > Arac izinleri > ft_exec).");
    }

    ExecTarget target;
    std::string err;
    if (!ResolveSystem(system, cfg, target, err)) return Fail("Error: " + err);
    if (target.kind == TargetKind::K8s && !cfg.mcpAllowK8s) {
        return Deny(a, "Kubernetes hedefleri kapali (Ayarlar > MCP > Arac izinleri > Kubernetes hedefleri).");
    }
    if (cfg.mcpApproval && !AskApproval("ft_exec", system, "Komut:\n" + command)) {
        return Deny(a, "Kullanici bu komutu onaylamadi.");
    }

    ExecResult res = AgentlessExecutor::Exec(target, command, static_cast<int>(timeout), static_cast<int>(maxLines));
    a.hasExit = true;
    a.exitCode = res.exitCode;
    if (res.exitCode != 0) {
        std::string prefix = "[Process exited with code " + std::to_string(res.exitCode) + "]\n";
        return { prefix + (res.output.empty() ? "(no output)" : res.output), true };
    }
    return { res.output.empty() ? "(Command completed with no output)" : res.output, false };
}

ToolResult HandleFtFs(const json::Value& args, const Settings& cfg, AuditRec& a) {
    const std::string system = args["system"].as_string("local");
    const std::string action = args["action"].as_string();
    const std::string path = args["path"].as_string();
    const std::string content = args["content"].as_string();
    const int offset = static_cast<int>(std::clamp<int64_t>(args["offset_lines"].as_int(0), 0, INT32_MAX));
    const int limit = static_cast<int>(std::clamp<int64_t>(args["limit_lines"].as_int(50), 1, 5000));
    a.action = action;
    a.system = system;
    a.detail = "path=" + path + (action == "write" ? " bytes=" + std::to_string(content.size()) : "");

    if (action.empty() || path.empty()) {
        return Fail("Error: 'action' and 'path' are required parameters.");
    }
    if (action != "list" && action != "read" && action != "write" && action != "info") {
        return Fail("Error: Unknown action '" + action + "'. Valid: list, read, write, info.");
    }
    if (!FilesAllowed(cfg)) {
        return Deny(a, "ft_fs izni kapali (Ayarlar > MCP > Arac izinleri > ft_fs).");
    }
    if (action == "write" && cfg.mcpReadOnly) {
        return Deny(a, "Dosya yazma salt okunur modda kapali (Ayarlar > MCP > Salt okunur mod).");
    }

    ExecTarget target;
    std::string err;
    if (!ResolveSystem(system, cfg, target, err)) return Fail("Error: " + err);
    if (target.kind == TargetKind::K8s && !cfg.mcpAllowK8s) {
        return Deny(a, "Kubernetes hedefleri kapali (Ayarlar > MCP > Arac izinleri > Kubernetes hedefleri).");
    }
    if (action == "write" && cfg.mcpApproval &&
        !AskApproval("ft_fs write", system,
                     "Dosya: " + path + "\nBoyut: " + std::to_string(content.size()) + " bayt\n\n"
                     "Icerik (bas kismi):\n" + Clip(content, 300))) {
        return Deny(a, "Kullanici bu dosya yazmasini onaylamadi.");
    }

    ExecResult res;
    if (action == "list") {
        res = AgentlessExecutor::ListFiles(target, path, limit);
    } else if (action == "read") {
        res = AgentlessExecutor::ReadFile(target, path, offset, limit);
    } else if (action == "write") {
        res = AgentlessExecutor::WriteFile(target, path, content);
    } else {
        res = AgentlessExecutor::GetFileInfo(target, path);
    }
    a.hasExit = true;
    a.exitCode = res.exitCode;

    // Basarisiz cagri bos ya da basarili gorunen metin olarak donmesin
    if (res.exitCode != 0) {
        if (res.output.empty()) {
            return Fail("Error: ft_fs " + action + " failed (exit code " + std::to_string(res.exitCode) + ", no output).");
        }
        if (StartsWith(res.output, "Error:")) return Fail(res.output);
        return Fail("[Process exited with code " + std::to_string(res.exitCode) + "]\n" + res.output);
    }
    if (StartsWith(res.output, "Error:")) return Fail(res.output);
    if (res.output.empty()) {
        return { action == "list" ? "(empty directory)" : "(no output)", false };
    }
    return { res.output, false };
}

ToolResult HandleFtVault(const json::Value& args, const Settings& cfg, AuditRec& a) {
    const std::string action = Lower(Trim(args["action"].as_string()));
    a.action = action;

    if (action == "list_known_hosts") {
        const std::string filter = Lower(Trim(args["filter"].as_string()));
        a.detail = "filter=" + filter;
        KnownHostsService kh;
        kh.Load();
        std::ostringstream oss;
        oss << "=== Known Hosts (" << WideToUtf8(kh.GetFilePath()) << ") ===\n";
        int shown = 0;
        for (const auto& e : kh.Entries()) {
            const std::string pat = WideToUtf8(e.hostPattern);
            const std::string res = WideToUtf8(e.resolvedHost);
            const std::string kt = WideToUtf8(e.keyType);
            const std::string fp = WideToUtf8(e.fingerprint);
            if (!filter.empty() && Lower(pat).find(filter) == std::string::npos &&
                Lower(res).find(filter) == std::string::npos) {
                continue;
            }
            oss << "- " << (res.empty() ? pat : (res + " [" + pat + "]"))
                << " | type=" << kt
                << " | fp=" << fp
                << (e.isHashed ? " | hashed=yes" : "")
                << (e.isRevoked ? " | REVOKED" : "") << "\n";
            ++shown;
        }
        if (shown == 0) oss << "(No matching known_hosts entries)\n";
        return { oss.str(), false };
    }

    Inventory inv;
    inv.Load(DataDir());

    auto findHostLoose = [&](const std::string& spec) -> Host* {
        if (spec.empty()) return nullptr;
        const std::wstring wspec = Utf8ToWide(spec);
        if (Host* h = inv.FindHost(wspec)) return h;
        for (auto& h : inv.hosts()) {
            if (_wcsicmp(h.Display().c_str(), wspec.c_str()) == 0 ||
                _wcsicmp(h.address.c_str(), wspec.c_str()) == 0 ||
                _wcsicmp(h.Target().c_str(), wspec.c_str()) == 0) {
                return &h;
            }
        }
        return nullptr;
    };

    if (action == "list") {
        const std::string filter = Lower(Trim(args["filter"].as_string()));
        const std::string groupFilter = Lower(Trim(args["group"].as_string()));
        a.detail = "filter=" + filter + " group=" + groupFilter;

        std::ostringstream oss;
        oss << "=== FullTerminal Vault Hosts ===\n";
        int hostCount = 0;
        for (const auto& h : inv.hosts()) {
            const std::string id = WideToUtf8(h.id);
            const std::string disp = WideToUtf8(h.Display());
            const std::string tgt = WideToUtf8(h.Target());
            const std::string grp = WideToUtf8(h.group);
            const std::string tags = WideToUtf8(h.tags);
            if (!groupFilter.empty() && Lower(grp) != groupFilter) continue;
            if (!filter.empty() &&
                Lower(id).find(filter) == std::string::npos &&
                Lower(disp).find(filter) == std::string::npos &&
                Lower(tgt).find(filter) == std::string::npos &&
                Lower(grp).find(filter) == std::string::npos &&
                Lower(tags).find(filter) == std::string::npos) {
                continue;
            }
            const bool hasPw = !h.password.empty() || h.secretLocked;
            oss << "- ID: " << id
                << " | " << disp << " (" << tgt << ":" << h.port << ")"
                << " | auth=" << AuthKindName(h.kind);
            if (!grp.empty()) oss << " | group=" << grp;
            if (!tags.empty()) oss << " | tags=" << tags;
            if (!h.jumpHost.empty()) oss << " | jump=" << WideToUtf8(h.jumpHost);
            if (h.production) oss << " | prod=yes";
            if (!h.identityId.empty()) oss << " | identity=" << WideToUtf8(h.identityId);
            const std::string keyDisp = SafeKeyDisplay(h.keyPath);
            if (!keyDisp.empty()) oss << " | key=" << keyDisp;
            oss << " | has_password=" << (hasPw ? "yes" : "no");
            if (!h.notes.empty()) oss << " | notes=" << OneLine(WideToUtf8(h.notes));
            oss << "\n";
            ++hostCount;
        }
        if (hostCount == 0) oss << "(No matching hosts)\n";

        oss << "\n=== Keychain Identities ===\n";
        int idCount = 0;
        for (const auto& i : inv.identities()) {
            const std::string iid = WideToUtf8(i.id);
            const std::string nm = WideToUtf8(i.name);
            const std::string usr = WideToUtf8(i.username);
            if (!filter.empty() &&
                Lower(iid).find(filter) == std::string::npos &&
                Lower(nm).find(filter) == std::string::npos &&
                Lower(usr).find(filter) == std::string::npos) {
                continue;
            }
            const bool hasPw = !i.password.empty() || i.secretLocked;
            oss << "- ID: " << iid
                << " | " << nm << " (user: " << usr << ")"
                << " | auth=" << AuthKindName(i.kind);
            const std::string keyDisp = SafeKeyDisplay(i.keyPath);
            if (!keyDisp.empty()) oss << " | key=" << keyDisp;
            if (!i.publicKeyPath.empty()) oss << " | pub=" << WideToUtf8(i.publicKeyPath);
            oss << " | has_password=" << (hasPw ? "yes" : "no") << "\n";
            ++idCount;
        }
        if (idCount == 0) oss << "(No matching identities)\n";
        return { oss.str(), false };
    }

    if (action == "get_host") {
        const std::string spec = Trim(args["id"].as_string());
        a.detail = "id=" + spec;
        if (spec.empty()) return Fail("Error: 'id' (host ID, label, or address) is required for get_host.");
        const Host* h = findHostLoose(spec);
        if (!h) return Fail("Error: host '" + spec + "' not found in vault.");

        std::ostringstream oss;
        oss << "ID: " << WideToUtf8(h->id) << "\n"
            << "Label: " << WideToUtf8(h->label) << "\n"
            << "Address: " << WideToUtf8(h->address) << "\n"
            << "Port: " << h->port << "\n"
            << "Username: " << WideToUtf8(h->username) << "\n"
            << "Auth: " << AuthKindName(h->kind) << "\n"
            << "Identity ID: " << WideToUtf8(h->identityId) << "\n"
            << "Key Path: " << SafeKeyDisplay(h->keyPath) << "\n"
            << "Public Key Path: " << WideToUtf8(h->publicKeyPath) << "\n"
            << "Cert Path: " << WideToUtf8(h->certPath) << "\n"
            << "Group: " << WideToUtf8(h->group) << "\n"
            << "Tags: " << WideToUtf8(h->tags) << "\n"
            << "Jump Host: " << WideToUtf8(h->jumpHost) << "\n"
            << "Production: " << (h->production ? "yes" : "no") << "\n"
            << "Has Password: " << ((!h->password.empty() || h->secretLocked) ? "yes" : "no") << "\n"
            << "Notes: " << WideToUtf8(h->notes) << "\n";
        return { oss.str(), false };
    }

    static const char* const kWriteActions[] = {
        "add_host", "update_host", "remove_host",
        "add_identity", "update_identity", "remove_identity",
        "generate_key", "remove_known_host", "import_ssh_config"
    };
    const bool isWrite = std::any_of(std::begin(kWriteActions), std::end(kWriteActions),
                                     [&](const char* w) { return action == w; });
    if (!isWrite) {
        return Fail("Error: Unknown vault action '" + action + "'.");
    }
    if (cfg.mcpReadOnly) {
        return Deny(a, "Kasa degisikligi salt okunur modda kapali (Ayarlar > MCP > Salt okunur mod).");
    }

    auto validateHostCandidate = [&](const Host& h, std::string& outErr) -> bool {
        const std::string addr = WideToUtf8(h.address);
        const std::string user = WideToUtf8(h.username);
        const std::string jump = WideToUtf8(h.jumpHost);
        if (addr.empty()) { outErr = "'address' is required."; return false; }
        if (!SafeToken(addr)) {
            outErr = "invalid address '" + addr + "' (must not start with '-' or contain spaces/quotes).";
            return false;
        }
        if (!user.empty() && !SafeToken(user)) { outErr = "invalid username '" + user + "'."; return false; }
        if (!jump.empty() && !SafeToken(jump)) { outErr = "invalid jump_host '" + jump + "'."; return false; }
        if (h.port < 1 || h.port > 65535) { outErr = "port must be between 1 and 65535."; return false; }
        if (!h.identityId.empty() && !inv.FindIdentity(h.identityId)) {
            outErr = "identity_id '" + WideToUtf8(h.identityId) + "' not found in vault.";
            return false;
        }
        std::wstring verr;
        if (!Inventory::ValidateSshFields(h, &verr)) {
            outErr = WideToUtf8(verr);
            return false;
        }
        return true;
    };

    if (action == "add_host") {
        Host cand;
        cand.label = Utf8ToWide(SingleLineField(args["label"].as_string()));
        cand.address = Utf8ToWide(Trim(args["address"].as_string()));
        cand.port = static_cast<int>(args["port"].as_int(22));
        cand.username = Utf8ToWide(Trim(args["username"].as_string()));
        cand.keyPath = Utf8ToWide(Trim(args["key_path"].as_string()));
        cand.publicKeyPath = Utf8ToWide(Trim(args["public_key_path"].as_string()));
        cand.certPath = Utf8ToWide(Trim(args["cert_path"].as_string()));
        cand.identityId = Utf8ToWide(Trim(args["identity_id"].as_string()));
        cand.group = Utf8ToWide(SingleLineField(args["group"].as_string()));
        cand.tags = Utf8ToWide(SingleLineField(args["tags"].as_string()));
        cand.jumpHost = Utf8ToWide(Trim(args["jump_host"].as_string()));
        cand.notes = Utf8ToWide(args["notes"].as_string());
        cand.production = args["production"].as_bool(false);
        if (args.has("accent") && args["accent"].is_number()) {
            cand.accent = static_cast<uint32_t>(std::max<int64_t>(0, args["accent"].as_int()));
        }
        const std::string password = args["password"].as_string();
        if (!password.empty()) cand.password = Utf8ToWide(password);

        if (args.has("auth") && !Trim(args["auth"].as_string()).empty()) {
            if (!ParseAuthKind(args["auth"].as_string(), cand.kind)) {
                return Fail("Error: invalid auth '" + args["auth"].as_string() + "' (valid: password, key, agent).");
            }
        } else {
            cand.kind = (!cand.keyPath.empty() && cand.password.empty()) ? AuthKind::Key : AuthKind::Password;
        }

        a.detail = "label=" + WideToUtf8(cand.label) + " address=" + WideToUtf8(cand.address) +
                   " user=" + WideToUtf8(cand.username) + " port=" + std::to_string(cand.port) +
                   " auth=" + AuthKindName(cand.kind) +
                   (cand.password.empty() ? "" : " has_password=yes");

        std::string verr;
        if (!validateHostCandidate(cand, verr)) return Fail("Error: " + verr);

        if (cfg.mcpApproval &&
            !AskApproval("ft_vault add_host", "-",
                         "Kasaya host eklenecek:\nEtiket: " + WideToUtf8(cand.label) +
                         "\nAdres: " + WideToUtf8(cand.address) +
                         "\nKullanici: " + WideToUtf8(cand.username) +
                         "\nPort: " + std::to_string(cand.port) +
                         "\nAuth: " + AuthKindName(cand.kind) +
                         (cand.group.empty() ? "" : ("\nGrup: " + WideToUtf8(cand.group))) +
                         (cand.jumpHost.empty() ? "" : ("\nJump: " + WideToUtf8(cand.jumpHost))) +
                         (cand.password.empty() ? "" : "\nParola: (saglandi, sifreli saklanacak)"))) {
            return Deny(a, "Kullanici host eklemeyi onaylamadi.");
        }

        Host& h = inv.AddHost();
        const std::wstring assignedId = h.id;
        h = std::move(cand);
        h.id = assignedId;
        const std::string display = WideToUtf8(h.Display());
        const std::string newId = WideToUtf8(h.id);
        inv.Save(DataDir());
        const bool synced = SyncGuiAfterWrite("vault", "MCP: Host added (" + display + ")");
        return { "Successfully added host '" + display + "' with ID: " + newId +
                 (synced ? " (GUI synced)" : ""), false };
    }

    if (action == "update_host") {
        const std::string id = Trim(args["id"].as_string());
        a.detail = "id=" + id;
        if (id.empty()) return Fail("Error: 'id' is required for update_host.");
        Host* existing = inv.FindHost(Utf8ToWide(id));
        if (!existing) return Fail("Error: no host with ID '" + id + "' in vault.");

        Host cand = *existing;
        if (args.has("label")) cand.label = Utf8ToWide(SingleLineField(args["label"].as_string()));
        if (args.has("address")) cand.address = Utf8ToWide(Trim(args["address"].as_string()));
        if (args.has("port") && args["port"].is_number()) cand.port = static_cast<int>(args["port"].as_int(22));
        if (args.has("username")) cand.username = Utf8ToWide(Trim(args["username"].as_string()));
        if (args.has("key_path")) cand.keyPath = Utf8ToWide(Trim(args["key_path"].as_string()));
        if (args.has("public_key_path")) cand.publicKeyPath = Utf8ToWide(Trim(args["public_key_path"].as_string()));
        if (args.has("cert_path")) cand.certPath = Utf8ToWide(Trim(args["cert_path"].as_string()));
        if (args.has("identity_id")) cand.identityId = Utf8ToWide(Trim(args["identity_id"].as_string()));
        if (args.has("group")) cand.group = Utf8ToWide(SingleLineField(args["group"].as_string()));
        if (args.has("tags")) cand.tags = Utf8ToWide(SingleLineField(args["tags"].as_string()));
        if (args.has("jump_host")) cand.jumpHost = Utf8ToWide(Trim(args["jump_host"].as_string()));
        if (args.has("notes")) cand.notes = Utf8ToWide(args["notes"].as_string());
        if (args.has("production") && args["production"].is_bool()) cand.production = args["production"].as_bool();
        if (args.has("accent") && args["accent"].is_number()) {
            cand.accent = static_cast<uint32_t>(std::max<int64_t>(0, args["accent"].as_int()));
        }
        if (args.has("auth") && !Trim(args["auth"].as_string()).empty()) {
            if (!ParseAuthKind(args["auth"].as_string(), cand.kind)) {
                return Fail("Error: invalid auth '" + args["auth"].as_string() + "'.");
            }
        }
        if (args["clear_password"].as_bool(false)) {
            cand.password.clear();
            cand.secretBlob.clear();
            cand.secretLocked = false;
        }
        if (args.has("password") && !args["password"].as_string().empty()) {
            cand.password = Utf8ToWide(args["password"].as_string());
            cand.secretBlob.clear();
            cand.secretLocked = false;
        }

        std::string verr;
        if (!validateHostCandidate(cand, verr)) return Fail("Error: " + verr);
        a.detail += " address=" + WideToUtf8(cand.address);

        if (cfg.mcpApproval &&
            !AskApproval("ft_vault update_host", "-",
                         "Host guncellenecek:\nID: " + id + "\nEtiket: " + WideToUtf8(cand.Display()) +
                         "\nAdres: " + WideToUtf8(cand.Target()) + ":" + std::to_string(cand.port))) {
            return Deny(a, "Kullanici host guncellemeyi onaylamadi.");
        }

        *existing = std::move(cand);
        const std::string display = WideToUtf8(existing->Display());
        inv.Save(DataDir());
        const bool synced = SyncGuiAfterWrite("vault", "MCP: Host updated (" + display + ")");
        return { "Successfully updated host '" + display + "' (ID: " + id + ")" +
                 (synced ? " (GUI synced)" : ""), false };
    }

    if (action == "remove_host") {
        const std::string id = Trim(args["id"].as_string());
        a.detail = "id=" + id;
        if (id.empty()) return Fail("Error: 'id' is required for remove_host.");
        const Host* h = inv.FindHost(Utf8ToWide(id));
        if (!h) return Fail("Error: no host with ID '" + id + "' in vault (see ft_vault list).");
        if (cfg.mcpApproval &&
            !AskApproval("ft_vault remove_host", "-",
                         "Kasadan host silinecek:\n" + WideToUtf8(h->Display()) + " (" + WideToUtf8(h->Target()) +
                         ")\nID: " + id)) {
            return Deny(a, "Kullanici host silmeyi onaylamadi.");
        }
        inv.RemoveHost(Utf8ToWide(id));
        inv.Save(DataDir());
        const bool synced = SyncGuiAfterWrite("vault", "MCP: Host removed");
        return { "Host with ID '" + id + "' removed from vault." + (synced ? " (GUI synced)" : ""), false };
    }

    if (action == "add_identity") {
        const std::string name = SingleLineField(args["name"].as_string());
        const std::string username = Trim(args["username"].as_string());
        const std::string password = args["password"].as_string();
        const std::string keyPath = Trim(args["key_path"].as_string());
        const std::string pubPath = Trim(args["public_key_path"].as_string());
        const std::string certPath = Trim(args["cert_path"].as_string());
        if (name.empty()) return Fail("Error: 'name' is required for add_identity.");
        if (!username.empty() && !SafeToken(username)) return Fail("Error: invalid username '" + username + "'.");

        AuthKind kind = (!keyPath.empty() && password.empty()) ? AuthKind::Key : AuthKind::Password;
        if (args.has("auth") && !Trim(args["auth"].as_string()).empty()) {
            if (!ParseAuthKind(args["auth"].as_string(), kind)) {
                return Fail("Error: invalid auth '" + args["auth"].as_string() + "'.");
            }
        }
        a.detail = "name=" + name + " user=" + username + " auth=" + AuthKindName(kind);

        if (cfg.mcpApproval &&
            !AskApproval("ft_vault add_identity", "-",
                         "Yeni kimlik (identity) eklenecek:\nAd: " + name +
                         "\nKullanici: " + username + "\nAuth: " + AuthKindName(kind))) {
            return Deny(a, "Kullanici kimlik eklemeyi onaylamadi.");
        }

        Identity& id = inv.AddIdentity();
        id.name = Utf8ToWide(name);
        id.username = Utf8ToWide(username);
        id.kind = kind;
        id.keyPath = Utf8ToWide(keyPath);
        id.publicKeyPath = Utf8ToWide(pubPath);
        id.certPath = Utf8ToWide(certPath);
        if (!password.empty()) id.password = Utf8ToWide(password);
        const std::string newId = WideToUtf8(id.id);
        inv.Save(DataDir());
        const bool synced = SyncGuiAfterWrite("vault", "MCP: Identity added (" + name + ")");
        return { "Successfully added identity '" + name + "' with ID: " + newId +
                 (synced ? " (GUI synced)" : ""), false };
    }

    if (action == "update_identity") {
        const std::string id = Trim(args["id"].as_string());
        a.detail = "id=" + id;
        if (id.empty()) return Fail("Error: 'id' is required for update_identity.");
        Identity* existing = inv.FindIdentity(Utf8ToWide(id));
        if (!existing) return Fail("Error: identity with ID '" + id + "' not found.");

        Identity cand = *existing;
        if (args.has("name")) {
            const std::string nm = SingleLineField(args["name"].as_string());
            if (nm.empty()) return Fail("Error: 'name' cannot be empty.");
            cand.name = Utf8ToWide(nm);
        }
        if (args.has("username")) {
            const std::string u = Trim(args["username"].as_string());
            if (!u.empty() && !SafeToken(u)) return Fail("Error: invalid username '" + u + "'.");
            cand.username = Utf8ToWide(u);
        }
        if (args.has("auth") && !Trim(args["auth"].as_string()).empty()) {
            if (!ParseAuthKind(args["auth"].as_string(), cand.kind)) {
                return Fail("Error: invalid auth '" + args["auth"].as_string() + "'.");
            }
        }
        if (args.has("key_path")) cand.keyPath = Utf8ToWide(Trim(args["key_path"].as_string()));
        if (args.has("public_key_path")) cand.publicKeyPath = Utf8ToWide(Trim(args["public_key_path"].as_string()));
        if (args.has("cert_path")) cand.certPath = Utf8ToWide(Trim(args["cert_path"].as_string()));
        if (args["clear_password"].as_bool(false)) {
            cand.password.clear();
            cand.secretBlob.clear();
            cand.secretLocked = false;
        }
        if (args.has("password") && !args["password"].as_string().empty()) {
            cand.password = Utf8ToWide(args["password"].as_string());
            cand.secretBlob.clear();
            cand.secretLocked = false;
        }

        if (cfg.mcpApproval &&
            !AskApproval("ft_vault update_identity", "-",
                         "Kimlik guncellenecek:\nID: " + id + "\nAd: " + WideToUtf8(cand.name))) {
            return Deny(a, "Kullanici kimlik guncellemeyi onaylamadi.");
        }

        *existing = std::move(cand);
        inv.Save(DataDir());
        const bool synced = SyncGuiAfterWrite("vault", "MCP: Identity updated");
        return { "Successfully updated identity '" + WideToUtf8(existing->name) + "' (ID: " + id + ")" +
                 (synced ? " (GUI synced)" : ""), false };
    }

    if (action == "remove_identity") {
        const std::string id = Trim(args["id"].as_string());
        a.detail = "id=" + id;
        if (id.empty()) return Fail("Error: 'id' is required for remove_identity.");
        const Identity* existing = inv.FindIdentity(Utf8ToWide(id));
        if (!existing) return Fail("Error: identity with ID '" + id + "' not found.");

        if (cfg.mcpApproval &&
            !AskApproval("ft_vault remove_identity", "-",
                         "Kimlik silinecek:\n" + WideToUtf8(existing->name) + "\nID: " + id)) {
            return Deny(a, "Kullanici kimlik silmeyi onaylamadi.");
        }
        inv.RemoveIdentity(Utf8ToWide(id));
        inv.Save(DataDir());
        const bool synced = SyncGuiAfterWrite("vault", "MCP: Identity removed");
        return { "Identity with ID '" + id + "' removed from vault." + (synced ? " (GUI synced)" : ""), false };
    }

    if (action == "generate_key") {
        const std::string keyName = Trim(args["key_name"].as_string());
        const std::string algoStr = Lower(Trim(args["algorithm"].as_string("ed25519")));
        const std::string comment = SingleLineField(args["comment"].as_string("FullTerminal"));
        const std::string passphrase = args["passphrase"].as_string();
        const bool regIdentity = args.has("register_identity") ? args["register_identity"].as_bool(true) : true;
        const std::string idName = SingleLineField(args["identity_name"].as_string(keyName));
        const std::string username = Trim(args["username"].as_string());

        a.detail = "key_name=" + keyName + " algo=" + algoStr;
        if (!SafeKeyFilename(keyName)) {
            return Fail("Error: invalid key_name '" + keyName + "' (allowed: A-Za-z0-9._-, max 64 chars, cannot start with '.' or '-').");
        }
        if (!SafeQuotedInput(comment) || !SafeQuotedInput(passphrase)) {
            return Fail("Error: comment and passphrase must not contain quotes, backslashes, or control characters.");
        }
        if (!username.empty() && !SafeToken(username)) {
            return Fail("Error: invalid username '" + username + "'.");
        }

        KeyAlgorithm algo = KeyAlgorithm::Ed25519;
        if (algoStr == "ed25519") algo = KeyAlgorithm::Ed25519;
        else if (algoStr == "rsa4096" || algoStr == "rsa") algo = KeyAlgorithm::Rsa4096;
        else if (algoStr == "ecdsa256" || algoStr == "ecdsa") algo = KeyAlgorithm::Ecdsa256;
        else return Fail("Error: invalid algorithm '" + algoStr + "' (valid: ed25519, rsa4096, ecdsa256).");

        const std::filesystem::path keysDir = std::filesystem::path(DataDir()) / "keys";
        const std::filesystem::path privPath = keysDir / Utf8ToWide(keyName);
        const std::filesystem::path pubPath = keysDir / Utf8ToWide(keyName + ".pub");
        std::error_code ec;
        if (std::filesystem::exists(privPath, ec) || std::filesystem::exists(pubPath, ec)) {
            return Fail("Error: key '" + keyName + "' already exists in " + WideToUtf8(keysDir.wstring()) + ".");
        }

        if (cfg.mcpApproval &&
            !AskApproval("ft_vault generate_key", "-",
                         "Yeni SSH anahtar cifti uretilecek:\nDosya: " + keyName +
                         "\nAlgoritma: " + algoStr +
                         "\nKimlik kaydi: " + (regIdentity ? "evet" : "hayir"))) {
            return Deny(a, "Kullanici anahtar uretimini onaylamadi.");
        }

        const KeyGenResult res = KeyGenService::GenerateKey(
            algo, Utf8ToWide(keyName), Utf8ToWide(passphrase), Utf8ToWide(comment), keysDir.wstring());
        if (!res.success) {
            return Fail("Error generating SSH key: " + WideToUtf8(res.error));
        }

        std::string pubText;
        {
            std::ifstream pubIn(std::filesystem::path(res.publicKeyPath), std::ios::binary);
            if (pubIn.is_open()) {
                std::getline(pubIn, pubText);
                while (!pubText.empty() && (pubText.back() == '\r' || pubText.back() == '\n')) pubText.pop_back();
            }
        }

        std::string createdIdentityId;
        if (regIdentity) {
            Identity& id = inv.AddIdentity();
            id.name = Utf8ToWide(idName.empty() ? keyName : idName);
            id.username = Utf8ToWide(username);
            id.kind = AuthKind::Key;
            id.keyPath = res.privateKeyPath;
            id.publicKeyPath = res.publicKeyPath;
            if (!passphrase.empty()) id.passphrase = Utf8ToWide(passphrase);
            createdIdentityId = WideToUtf8(id.id);
            inv.Save(DataDir());
            SyncGuiAfterWrite("vault", "MCP: SSH key generated (" + keyName + ")");
        }

        std::ostringstream oss;
        oss << "Generated SSH key pair (" << algoStr << ")\n"
            << "Private Key Path: " << WideToUtf8(res.privateKeyPath) << "\n"
            << "Public Key Path: " << WideToUtf8(res.publicKeyPath) << "\n";
        if (!createdIdentityId.empty()) {
            oss << "Registered Identity ID: " << createdIdentityId << "\n";
        }
        if (!pubText.empty()) {
            oss << "Public Key:\n" << pubText << "\n";
        }
        return { oss.str(), false };
    }

    if (action == "remove_known_host") {
        const std::string host = Trim(args["host"].as_string());
        a.detail = "host=" + host;
        if (host.empty()) return Fail("Error: 'host' is required for remove_known_host.");
        KnownHostsService kh;
        kh.Load();
        if (cfg.mcpApproval &&
            !AskApproval("ft_vault remove_known_host", "-",
                         "known_hosts icinden su host silinecek:\n" + host)) {
            return Deny(a, "Kullanici known_hosts silmeyi onaylamadi.");
        }
        if (!kh.DeleteHost(Utf8ToWide(host))) {
            return Fail("Error: host '" + host + "' not found in known_hosts.");
        }
        const bool synced = SyncGuiAfterWrite("vault", "MCP: known_hosts updated");
        return { "Removed '" + host + "' from known_hosts." + (synced ? " (GUI synced)" : ""), false };
    }

    // import_ssh_config
    if (cfg.mcpApproval &&
        !AskApproval("ft_vault import_ssh_config", "-",
                     "~/.ssh config, anahtarlar ve known_hosts kasaya aktarilacak.")) {
        return Deny(a, "Kullanici ~/.ssh ice aktarimini onaylamadi.");
    }
    KnownHostsService kh;
    kh.Load();
    const size_t keysImported = inv.ImportSshKeysFromDisk();
    const size_t hostsImported = inv.ImportKnownHostsAndConfig(kh);
    inv.Save(DataDir());
    const bool synced = SyncGuiAfterWrite("vault", "MCP: Imported ~/.ssh config");
    std::ostringstream oss;
    oss << "Imported ~/.ssh config: " << keysImported << " identities/keys, "
        << hostsImported << " hosts." << (synced ? " (GUI synced)" : "");
    return { oss.str(), false };
}

ToolResult HandleFtSnippet(const json::Value& args, const Settings& cfg, AuditRec& a) {
    const std::string action = Lower(Trim(args["action"].as_string()));
    a.action = action;

    SnippetModel sm;
    sm.Load(DataDir());

    if (action == "list") {
        const std::string category = SingleLineField(args["category"].as_string());
        const std::string search = SingleLineField(args["search"].as_string());
        const bool includeBuiltin = args.has("include_builtin") ? args["include_builtin"].as_bool(true) : true;
        a.detail = "cat=" + category + " search=" + search;

        const auto items = sm.GetFiltered(Utf8ToWide(category), Utf8ToWide(search));
        std::ostringstream oss;
        oss << "=== FullTerminal Snippets & K8s Templates ===\n";
        int count = 0;
        for (const auto& s : items) {
            if (!includeBuiltin && !s.isCustom) continue;
            oss << "- ID: " << WideToUtf8(s.id)
                << " | " << (s.isCustom ? "custom" : "builtin")
                << " | " << (s.isYaml ? "YAML" : "CMD")
                << " | cat=" << WideToUtf8(s.category)
                << " | title=" << WideToUtf8(s.title);
            if (!s.description.empty()) oss << " | desc=" << OneLine(WideToUtf8(s.description));
            const std::string previewSrc = s.command.empty() ? WideToUtf8(s.yamlContent) : WideToUtf8(s.command);
            oss << "\n  preview: " << Clip(OneLine(previewSrc), 140) << "\n";
            ++count;
        }
        if (count == 0) oss << "(No matching snippets found)\n";
        return { oss.str(), false };
    }

    if (action == "get") {
        const std::string id = Trim(args["id"].as_string());
        a.detail = "id=" + id;
        if (id.empty()) return Fail("Error: 'id' is required for get.");
        const Snippet* s = sm.FindSnippet(Utf8ToWide(id));
        if (!s) return Fail("Error: snippet '" + id + "' not found.");

        std::ostringstream oss;
        oss << "ID: " << WideToUtf8(s->id) << "\n"
            << "Title: " << WideToUtf8(s->title) << "\n"
            << "Category: " << WideToUtf8(s->category) << "\n"
            << "Custom: " << (s->isCustom ? "yes" : "no") << "\n"
            << "Is YAML: " << (s->isYaml ? "yes" : "no") << "\n"
            << "Description: " << WideToUtf8(s->description) << "\n";
        if (!s->command.empty()) oss << "\n--- Command ---\n" << WideToUtf8(s->command) << "\n";
        if (!s->yamlContent.empty()) oss << "\n--- YAML ---\n" << WideToUtf8(s->yamlContent) << "\n";
        return { oss.str(), false };
    }

    if (action != "add" && action != "update" && action != "remove" && action != "export_yaml") {
        return Fail("Error: Unknown snippet action '" + action + "'. Valid: list, get, add, update, remove, export_yaml.");
    }
    if (cfg.mcpReadOnly) {
        return Deny(a, "Snippet degisikligi salt okunur modda kapali (Ayarlar > MCP > Salt okunur mod).");
    }

    if (action == "add") {
        const std::string title = SingleLineField(args["title"].as_string());
        const std::string command = args["command"].as_string();
        const bool isYaml = args["is_yaml"].as_bool(false);
        const std::string yaml = args["yaml_content"].as_string();
        const std::string category = SingleLineField(args["category"].as_string(isYaml ? "K8s" : "Custom"));
        const std::string desc = SingleLineField(args["description"].as_string());
        a.detail = "title=" + title + " cat=" + category + (isYaml ? " yaml=1" : "");

        if (title.empty()) return Fail("Error: 'title' is required for add.");
        if (!isYaml && command.empty()) return Fail("Error: 'command' is required for command snippets.");
        if (isYaml && yaml.empty() && command.empty()) return Fail("Error: 'yaml_content' or 'command' is required for YAML snippets.");

        if (cfg.mcpApproval &&
            !AskApproval("ft_snippet add", "-",
                         "Yeni kisayol/snippet eklenecek:\nBaslik: " + title +
                         "\nKategori: " + category +
                         "\nIcerik:\n" + Clip(isYaml && !yaml.empty() ? yaml : command, 350))) {
            return Deny(a, "Kullanici snippet eklemeyi onaylamadi.");
        }

        std::wstring newId;
        if (!sm.AddSnippet(Utf8ToWide(title), Utf8ToWide(command), Utf8ToWide(category),
                           Utf8ToWide(desc), isYaml, Utf8ToWide(yaml), &newId)) {
            return Fail("Error: failed to add snippet.");
        }
        const bool synced = SyncGuiAfterWrite("snippets", "MCP: Snippet added (" + title + ")");
        return { "Successfully added snippet '" + title + "' with ID: " + WideToUtf8(newId) +
                 (synced ? " (GUI synced)" : ""), false };
    }

    if (action == "update") {
        const std::string id = Trim(args["id"].as_string());
        a.detail = "id=" + id;
        if (id.empty()) return Fail("Error: 'id' is required for update.");
        const Snippet* cur = sm.FindSnippet(Utf8ToWide(id));
        if (!cur) return Fail("Error: snippet '" + id + "' not found.");
        if (!cur->isCustom) return Fail("Error: built-in snippets cannot be modified; use 'add' to create a custom snippet.");

        const std::string title = args.has("title") ? SingleLineField(args["title"].as_string()) : WideToUtf8(cur->title);
        const std::string command = args.has("command") ? args["command"].as_string() : WideToUtf8(cur->command);
        const std::string category = args.has("category") ? SingleLineField(args["category"].as_string()) : WideToUtf8(cur->category);
        const std::string desc = args.has("description") ? SingleLineField(args["description"].as_string()) : WideToUtf8(cur->description);
        const bool isYaml = args.has("is_yaml") ? args["is_yaml"].as_bool(cur->isYaml) : cur->isYaml;
        const std::string yaml = args.has("yaml_content") ? args["yaml_content"].as_string() : WideToUtf8(cur->yamlContent);
        if (title.empty()) return Fail("Error: 'title' cannot be empty.");

        if (cfg.mcpApproval &&
            !AskApproval("ft_snippet update", "-",
                         "Snippet guncellenecek:\nID: " + id + "\nBaslik: " + title)) {
            return Deny(a, "Kullanici snippet guncellemeyi onaylamadi.");
        }
        if (!sm.UpdateSnippet(Utf8ToWide(id), Utf8ToWide(title), Utf8ToWide(command),
                              Utf8ToWide(category), Utf8ToWide(desc), isYaml, Utf8ToWide(yaml))) {
            return Fail("Error: failed to update snippet '" + id + "'.");
        }
        const bool synced = SyncGuiAfterWrite("snippets", "MCP: Snippet updated (" + title + ")");
        return { "Successfully updated snippet '" + title + "' (ID: " + id + ")" +
                 (synced ? " (GUI synced)" : ""), false };
    }

    if (action == "remove") {
        const std::string id = Trim(args["id"].as_string());
        a.detail = "id=" + id;
        if (id.empty()) return Fail("Error: 'id' is required for remove.");
        const Snippet* cur = sm.FindSnippet(Utf8ToWide(id));
        if (!cur) return Fail("Error: snippet '" + id + "' not found.");
        if (!cur->isCustom) return Fail("Error: built-in default snippets cannot be removed.");

        if (cfg.mcpApproval &&
            !AskApproval("ft_snippet remove", "-",
                         "Snippet silinecek:\n" + WideToUtf8(cur->title) + "\nID: " + id)) {
            return Deny(a, "Kullanici snippet silmeyi onaylamadi.");
        }
        if (!sm.DeleteSnippet(Utf8ToWide(id))) {
            return Fail("Error: failed to delete snippet '" + id + "'.");
        }
        const bool synced = SyncGuiAfterWrite("snippets", "MCP: Snippet removed");
        return { "Snippet '" + id + "' removed." + (synced ? " (GUI synced)" : ""), false };
    }

    // export_yaml
    const std::string id = Trim(args["id"].as_string());
    a.detail = "id=" + id;
    if (id.empty()) return Fail("Error: 'id' is required for export_yaml.");
    const Snippet* cur = sm.FindSnippet(Utf8ToWide(id));
    if (!cur) return Fail("Error: snippet '" + id + "' not found.");
    if (cur->yamlContent.empty()) return Fail("Error: snippet '" + id + "' has no YAML content.");

    const std::wstring k8sDir = (std::filesystem::path(DataDir()) / "k8s").wstring();
    if (cfg.mcpApproval &&
        !AskApproval("ft_snippet export_yaml", "-",
                     "Snippet YAML dosyasi k8s klasorune aktarilacak:\n" + WideToUtf8(cur->title))) {
        return Deny(a, "Kullanici YAML disa aktarimini onaylamadi.");
    }
    std::wstring outPath;
    if (!sm.ExportYaml(*cur, k8sDir, outPath)) {
        return Fail("Error: failed to export YAML snippet.");
    }
    K8sManager::Instance().Rescan(DataDir());
    const bool synced = SyncGuiAfterWrite("k8s", "MCP: YAML exported (" + WideToUtf8(cur->title) + ")");
    return { "Exported YAML to: " + WideToUtf8(outPath) + (synced ? " (GUI synced)" : ""), false };
}

ToolResult HandleFtK8s(const json::Value& args, const Settings& cfg, AuditRec& a) {
    const std::string action = Lower(Trim(args["action"].as_string()));
    a.action = action;

    K8sManager& km = K8sManager::Instance();
    km.Rescan(DataDir());

    auto isKubeconfigFile = [&](const std::wstring& fname) -> bool {
        for (const auto& kc : km.Kubeconfigs()) {
            const std::wstring kcName = std::filesystem::path(kc.path).filename().wstring();
            if (_wcsicmp(kcName.c_str(), fname.c_str()) == 0) return true;
        }
        return false;
    };

    if (action == "list") {
        std::ostringstream oss;
        oss << "=== Kubernetes Kubeconfigs (" << km.KubeconfigCount() << ") ===\n";
        const auto& kcs = km.Kubeconfigs();
        for (size_t i = 0; i < kcs.size(); ++i) {
            const std::string fname = WideToUtf8(std::filesystem::path(kcs[i].path).filename().wstring());
            oss << "[" << i << "] " << fname << (i == 0 ? " [ACTIVE]" : "")
                << " | current-context=" << (kcs[i].currentContext.empty() ? "-" : kcs[i].currentContext) << "\n";
            for (const auto& c : kcs[i].contexts) {
                oss << "    - context=" << c.name
                    << (c.cluster.empty() ? "" : (" cluster=" + c.cluster))
                    << (c.ns.empty() ? "" : (" ns=" + c.ns)) << "\n";
            }
        }
        if (kcs.empty()) oss << "(No kubeconfigs loaded)\n";

        oss << "\n=== Loaded YAML Files ===\n";
        for (const auto& fp : km.LoadedFiles()) {
            oss << "- " << WideToUtf8(std::filesystem::path(fp).filename().wstring()) << "\n";
        }
        if (km.LoadedFiles().empty()) oss << "(No YAML files in portable_data/k8s)\n";

        oss << "\n=== Discovered K8s Resources ===\n";
        for (const auto& r : km.Resources()) {
            oss << "- " << r.kind << " | " << r.ns << "/" << r.name;
            if (!r.image.empty()) oss << " | image=" << r.image;
            if (r.port > 0) oss << " | port=" << r.port;
            oss << " | file=" << r.sourceFile;
            if (K8sManager::IsExecKind(r.kind)) {
                oss << " | system=k8s:" << r.ns << "/" << (r.kind == "Pod" ? r.name : (Lower(r.kind) + "/" + r.name));
            }
            oss << "\n";
        }
        if (km.Resources().empty()) oss << "(No resources parsed)\n";
        return { oss.str(), false };
    }

    if (action == "get_yaml") {
        const std::string filename = Trim(args["filename"].as_string());
        a.detail = "filename=" + filename;
        if (!SafeFileBasename(filename)) {
            return Fail("Error: invalid filename '" + filename + "' (must be a safe basename without path separators or '..').");
        }
        const std::wstring wname = Utf8ToWide(filename);
        if (isKubeconfigFile(wname)) {
            for (const auto& kc : km.Kubeconfigs()) {
                const std::wstring kcName = std::filesystem::path(kc.path).filename().wstring();
                if (_wcsicmp(kcName.c_str(), wname.c_str()) == 0) {
                    std::ostringstream oss;
                    oss << "Kubeconfig: " << WideToUtf8(kcName) << "\n"
                        << "Current Context: " << (kc.currentContext.empty() ? "-" : kc.currentContext) << "\n"
                        << "[Redacted: kubeconfig credentials/tokens/keys are never returned over MCP]\n"
                        << "Contexts:\n";
                    for (const auto& c : kc.contexts) {
                        oss << "- " << c.name << " (cluster=" << c.cluster << ", ns=" << (c.ns.empty() ? "default" : c.ns) << ")\n";
                    }
                    return { oss.str(), false };
                }
            }
        }

        const std::filesystem::path target = std::filesystem::path(DataDir()) / "k8s" / wname;
        std::error_code ec;
        if (!std::filesystem::exists(target, ec) || !std::filesystem::is_regular_file(target, ec)) {
            return Fail("Error: YAML file '" + filename + "' not found in portable_data/k8s.");
        }
        std::ifstream ifs(target, std::ios::binary);
        if (!ifs.is_open()) return Fail("Error: failed to read '" + filename + "'.");
        std::string raw((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        const ExecResult guarded = AgentlessExecutor::ApplyContextGuard(raw, 0, 120, 4000);
        return { guarded.output, false };
    }

    static const char* const kWriteActions[] = {
        "add_yaml", "import_file", "remove_yaml",
        "set_active_kubeconfig", "set_active_context",
        "export_inventory", "push_kubeconfig"
    };
    const bool isWrite = std::any_of(std::begin(kWriteActions), std::end(kWriteActions),
                                     [&](const char* w) { return action == w; });
    if (!isWrite) {
        return Fail("Error: Unknown ft_k8s action '" + action + "'.");
    }
    if (cfg.mcpReadOnly) {
        return Deny(a, "Kubernetes yapilandirma degisikligi salt okunur modda kapali (Ayarlar > MCP > Salt okunur mod).");
    }

    if (action == "add_yaml") {
        const std::string filename = Trim(args["filename"].as_string());
        const std::string content = args["content"].as_string();
        const bool overwrite = args["overwrite"].as_bool(false);
        a.detail = "filename=" + filename + " bytes=" + std::to_string(content.size());

        if (!SafeFileBasename(filename)) {
            return Fail("Error: invalid filename '" + filename + "' (must be a safe basename without path separators or '..').");
        }
        if (content.empty()) return Fail("Error: 'content' is required for add_yaml.");
        if (content.size() > 2u * 1024 * 1024) return Fail("Error: content exceeds 2 MiB limit.");

        if (cfg.mcpApproval &&
            !AskApproval("ft_k8s add_yaml", "-",
                         "Kubernetes YAML dosyasi kaydedilecek:\nDosya: " + filename +
                         "\nBoyut: " + std::to_string(content.size()) + " bayt\n\nOnizleme:\n" + Clip(content, 300))) {
            return Deny(a, "Kullanici YAML eklemeyi onaylamadi.");
        }

        std::wstring savedPath, werr;
        if (!km.ImportYamlContent(Utf8ToWide(filename), content, overwrite, &savedPath, &werr)) {
            return Fail("Error: " + (werr.empty() ? std::string("failed to import YAML content.") : WideToUtf8(werr)));
        }
        const std::string savedName = WideToUtf8(std::filesystem::path(savedPath).filename().wstring());
        const bool synced = SyncGuiAfterWrite("k8s", "MCP: K8s YAML saved (" + savedName + ")");
        std::ostringstream oss;
        oss << "Saved Kubernetes file '" << savedName << "'.\n"
            << "Total resources: " << km.Resources().size()
            << " | Kubeconfigs: " << km.KubeconfigCount();
        if (!km.KubeContextSummary().empty()) {
            oss << " | Active: " << WideToUtf8(km.KubeContextSummary());
        }
        if (synced) oss << " (GUI synced)";
        return { oss.str(), false };
    }

    if (action == "import_file") {
        const std::string filePath = Trim(args["file_path"].as_string());
        a.detail = "file_path=" + filePath;
        if (filePath.empty()) return Fail("Error: 'file_path' is required for import_file.");

        if (cfg.mcpApproval &&
            !AskApproval("ft_k8s import_file", "-",
                         "Su YAML/kubeconfig dosyasi FullTerminal k8s klasorune aktarilacak:\n" + filePath)) {
            return Deny(a, "Kullanici dosya ice aktarimini onaylamadi.");
        }
        km.Init(DataDir());
        std::wstring werr;
        if (!km.ImportYamlFile(Utf8ToWide(filePath), &werr)) {
            return Fail("Error: " + (werr.empty() ? std::string("failed to import YAML file.") : WideToUtf8(werr)));
        }
        const bool synced = SyncGuiAfterWrite("k8s", "MCP: K8s YAML imported");
        return { "Imported YAML file. Resources: " + std::to_string(km.Resources().size()) +
                 ", Kubeconfigs: " + std::to_string(km.KubeconfigCount()) +
                 (synced ? " (GUI synced)" : ""), false };
    }

    if (action == "remove_yaml") {
        const std::string filename = Trim(args["filename"].as_string());
        a.detail = "filename=" + filename;
        if (!SafeFileBasename(filename)) {
            return Fail("Error: invalid filename '" + filename + "'.");
        }
        if (cfg.mcpApproval &&
            !AskApproval("ft_k8s remove_yaml", "-",
                         "Kubernetes YAML dosyasi silinecek:\n" + filename)) {
            return Deny(a, "Kullanici YAML silmeyi onaylamadi.");
        }
        std::wstring werr;
        if (!km.RemoveYamlFile(Utf8ToWide(filename), &werr)) {
            return Fail("Error: " + (werr.empty() ? std::string("failed to remove YAML file.") : WideToUtf8(werr)));
        }
        const bool synced = SyncGuiAfterWrite("k8s", "MCP: K8s YAML removed (" + filename + ")");
        return { "Removed Kubernetes file '" + filename + "'." + (synced ? " (GUI synced)" : ""), false };
    }

    auto resolveKubeconfigIndex = [&](size_t& outIdx, std::string& outErr) -> bool {
        const auto& kcs = km.Kubeconfigs();
        if (kcs.empty()) {
            outErr = "No kubeconfig files loaded in portable_data/k8s.";
            return false;
        }
        const std::string fname = Trim(args["filename"].as_string());
        if (!fname.empty()) {
            const std::wstring wname = Utf8ToWide(fname);
            for (size_t i = 0; i < kcs.size(); ++i) {
                const std::wstring kcName = std::filesystem::path(kcs[i].path).filename().wstring();
                if (_wcsicmp(kcName.c_str(), wname.c_str()) == 0) {
                    outIdx = i;
                    return true;
                }
            }
            outErr = "Kubeconfig '" + fname + "' not found.";
            return false;
        }
        const int64_t idx = args["index"].as_int(0);
        if (idx < 0 || static_cast<size_t>(idx) >= kcs.size()) {
            outErr = "Kubeconfig index out of range.";
            return false;
        }
        outIdx = static_cast<size_t>(idx);
        return true;
    };

    if (action == "set_active_kubeconfig") {
        size_t idx = 0;
        std::string err;
        if (!resolveKubeconfigIndex(idx, err)) return Fail("Error: " + err);
        const std::string targetName = WideToUtf8(std::filesystem::path(km.Kubeconfigs()[idx].path).filename().wstring());
        a.detail = "filename=" + targetName;

        if (cfg.mcpApproval &&
            !AskApproval("ft_k8s set_active_kubeconfig", "-",
                         "Aktif kubeconfig degistirilecek:\n" + targetName)) {
            return Deny(a, "Kullanici kubeconfig degistirmeyi onaylamadi.");
        }
        if (!km.SetActiveKubeconfig(idx)) return Fail("Error: failed to activate kubeconfig.");
        const bool synced = SyncGuiAfterWrite("k8s", "MCP: Kubeconfig -> " + targetName);
        return { "Active kubeconfig set to '" + targetName + "' (" + WideToUtf8(km.KubeContextSummary()) + ")." +
                 (synced ? " (GUI synced)" : ""), false };
    }

    if (action == "set_active_context") {
        const std::string contextName = Trim(args["context"].as_string());
        if (contextName.empty()) return Fail("Error: 'context' is required for set_active_context.");
        size_t idx = 0;
        std::string err;
        if (!resolveKubeconfigIndex(idx, err)) return Fail("Error: " + err);

        const auto& kc = km.Kubeconfigs()[idx];
        const bool ctxFound = std::any_of(kc.contexts.begin(), kc.contexts.end(),
                                          [&](const KubeContext& c) { return c.name == contextName; });
        if (!ctxFound) {
            return Fail("Error: context '" + contextName + "' not found in kubeconfig.");
        }
        a.detail = "context=" + contextName;

        if (cfg.mcpApproval &&
            !AskApproval("ft_k8s set_active_context", "-",
                         "Aktif Kubernetes context degistirilecek:\n" + contextName)) {
            return Deny(a, "Kullanici context degistirmeyi onaylamadi.");
        }
        if (!km.SetActiveContext(idx, contextName)) {
            return Fail("Error: failed to update active context.");
        }
        const bool synced = SyncGuiAfterWrite("k8s", "MCP: K8s context -> " + contextName);
        return { "Active context set to '" + contextName + "' (" + WideToUtf8(km.KubeContextSummary()) + ")." +
                 (synced ? " (GUI synced)" : ""), false };
    }

    if (action == "export_inventory") {
        const std::filesystem::path k8sDir = std::filesystem::path(DataDir()) / "k8s";
        std::error_code ec;
        std::filesystem::create_directories(k8sDir, ec);
        const std::wstring outPath = (k8sDir / L"fullterminal-export.yaml").wstring();
        a.detail = "path=" + WideToUtf8(outPath);

        if (cfg.mcpApproval &&
            !AskApproval("ft_k8s export_inventory", "-",
                         "FullTerminal envanteri Kubernetes YAML olarak diske yazilacak:\n" + WideToUtf8(outPath))) {
            return Deny(a, "Kullanici YAML disa aktarimini onaylamadi.");
        }
        Inventory inv;
        inv.Load(DataDir());
        std::wstring werr;
        if (!km.ExportInventory(inv, inv.FastNodes(), outPath, &werr)) {
            return Fail("Error: " + (werr.empty() ? std::string("failed to export inventory YAML.") : WideToUtf8(werr)));
        }
        const bool synced = SyncGuiAfterWrite("k8s", "MCP: Inventory exported to YAML");
        return { "Exported inventory Kubernetes YAML to: " + WideToUtf8(outPath) + (synced ? " (GUI synced)" : ""), false };
    }

    // push_kubeconfig
    if (!ExecAllowed(cfg)) {
        return Deny(a, "push_kubeconfig requires ft_exec permission and non-read-only mode.");
    }
    if (km.KubeconfigCount() == 0) {
        return Fail("Error: no kubeconfig files loaded in portable_data/k8s.");
    }
    const bool onlyActive = args["only_active_tab"].as_bool(false);
    const bool onlyIdle = args["only_idle_prompt"].as_bool(false);
    a.detail = "only_active=" + std::string(onlyActive ? "1" : "0") + " only_idle=" + (onlyIdle ? "1" : "0");

    if (cfg.mcpApproval &&
        !AskApproval("ft_k8s push_kubeconfig", "local",
                     "Acik yerel terminallere KUBECONFIG komutu gonderilecek:\n" + WideToUtf8(km.KubeContextSummary()))) {
        return Deny(a, "Kullanici KUBECONFIG gondermeyi onaylamadi.");
    }

    json::Value req = json::Value::Object();
    req["action"] = "k8s_push";
    req["only_active_tab"] = onlyActive;
    req["only_idle_prompt"] = onlyIdle;
    json::Value resp;
    std::string err;
    if (!McpBridge::CallGuiIfRunning(req, resp, err)) {
        return Fail("Error: FullTerminal GUI is not running (no open terminals to update).");
    }
    if (!resp["success"].as_bool()) {
        return Fail("Error from GUI: " + resp["error"].as_string());
    }
    return { "Pushed KUBECONFIG (" + resp["context"].as_string() + ") to " +
             std::to_string(resp["updated_terminals"].as_int()) + " terminal(s).", false };
}

ToolResult HandleFtTunnel(const json::Value& args, const Settings& cfg, AuditRec& a) {
    const std::string action = Lower(Trim(args["action"].as_string()));
    a.action = action;

    Inventory inv;
    inv.Load(DataDir());
    TunnelModel tm(inv);
    tm.Load(DataDir());

    auto typeStr = [](TunnelType t) -> const char* {
        switch (t) {
            case TunnelType::Local:   return "local (-L)";
            case TunnelType::Remote:  return "remote (-R)";
            case TunnelType::Dynamic: return "dynamic (-D)";
            default:                  return "local (-L)";
        }
    };

    if (action == "list") {
        std::map<std::string, json::Value> live;
        json::Value req = json::Value::Object();
        req["action"] = "tunnel";
        req["sub_action"] = "status";
        json::Value resp;
        std::string err;
        if (McpBridge::CallGuiIfRunning(req, resp, err) && resp["success"].as_bool() && resp["rules"].is_array()) {
            for (const auto& item : resp["rules"].arrVal) {
                live[item["id"].as_string()] = item;
            }
        }

        std::ostringstream oss;
        oss << "=== SSH Port Forwarding Tunnels ===\n";
        for (const auto& r : tm.Rules()) {
            const std::string id = WideToUtf8(r.id);
            bool running = r.running;
            int64_t pid = static_cast<int64_t>(r.pid);
            std::string lastErr = WideToUtf8(r.lastError);
            if (auto it = live.find(id); it != live.end()) {
                running = it->second["running"].as_bool();
                pid = it->second["pid"].as_int();
                lastErr = it->second["last_error"].as_string();
            }
            oss << "- ID: " << id
                << " | " << WideToUtf8(r.name)
                << " | host=" << WideToUtf8(r.hostDisplay) << " (" << WideToUtf8(r.hostId) << ")"
                << " | type=" << typeStr(r.type)
                << " | local_port=" << r.localPort;
            if (r.type != TunnelType::Dynamic) {
                oss << " -> " << WideToUtf8(r.remoteHost) << ":" << r.remotePort;
            }
            oss << " | status=" << (running ? "ACTIVE" : "STOPPED");
            if (running && pid > 0) oss << " (pid=" << pid << ")";
            if (!lastErr.empty()) oss << " | error=" << lastErr;
            oss << "\n";
        }
        if (tm.Rules().empty()) oss << "(No tunnels configured)\n";
        return { oss.str(), false };
    }

    if (action != "add" && action != "remove" && action != "start" && action != "stop") {
        return Fail("Error: Unknown tunnel action '" + action + "'. Valid: list, add, remove, start, stop.");
    }
    if (cfg.mcpReadOnly) {
        return Deny(a, "Tunel islemleri salt okunur modda kapali (Ayarlar > MCP > Salt okunur mod).");
    }

    if (action == "add") {
        const std::string name = SingleLineField(args["name"].as_string());
        const std::string hostSpec = Trim(args["host"].as_string());
        const std::string typeArg = Lower(Trim(args["type"].as_string("local")));
        const int64_t localPort = args["local_port"].as_int(8080);
        const std::string remoteHost = Trim(args["remote_host"].as_string("localhost"));
        const int64_t remotePort = args["remote_port"].as_int(80);
        const bool autoStart = args["auto_start"].as_bool(false);

        a.detail = "name=" + name + " host=" + hostSpec + " type=" + typeArg +
                   " lport=" + std::to_string(localPort) + " rhost=" + remoteHost + ":" + std::to_string(remotePort);

        if (name.empty() || hostSpec.empty()) {
            return Fail("Error: 'name' and 'host' are required for add.");
        }
        TunnelType ttype = TunnelType::Local;
        if (typeArg == "local" || typeArg == "l") ttype = TunnelType::Local;
        else if (typeArg == "remote" || typeArg == "r") ttype = TunnelType::Remote;
        else if (typeArg == "dynamic" || typeArg == "d" || typeArg == "socks5") ttype = TunnelType::Dynamic;
        else return Fail("Error: invalid tunnel type '" + typeArg + "' (valid: local, remote, dynamic).");

        if (localPort < 1 || localPort > 65535) return Fail("Error: local_port must be between 1 and 65535.");
        if (ttype != TunnelType::Dynamic) {
            if (!SafeToken(remoteHost)) {
                std::string invErr;
                Invalid(invErr, "remote_host", remoteHost);
                return Fail("Error: " + invErr);
            }
            if (remotePort < 1 || remotePort > 65535) return Fail("Error: remote_port must be between 1 and 65535.");
        }

        const Host* foundHost = inv.FindHost(Utf8ToWide(hostSpec));
        if (!foundHost) {
            const std::wstring wspec = Utf8ToWide(hostSpec);
            for (const auto& h : inv.hosts()) {
                if (_wcsicmp(h.Display().c_str(), wspec.c_str()) == 0 ||
                    _wcsicmp(h.address.c_str(), wspec.c_str()) == 0) {
                    foundHost = &h;
                    break;
                }
            }
        }
        if (!foundHost) {
            return Fail("Error: SSH host '" + hostSpec + "' not found in vault (see ft_vault list).");
        }

        if (cfg.mcpApproval &&
            !AskApproval("ft_tunnel add", WideToUtf8(foundHost->Display()),
                         "Yeni SSH tuneli eklenecek:\nAd: " + name +
                         "\nHost: " + WideToUtf8(foundHost->Display()) +
                         "\nTip: " + typeStr(ttype) +
                         "\nYerel Port: " + std::to_string(localPort) +
                         (ttype == TunnelType::Dynamic ? "" : ("\nHedef: " + remoteHost + ":" + std::to_string(remotePort))))) {
            return Deny(a, "Kullanici tunel eklemeyi onaylamadi.");
        }

        std::wstring newId;
        if (!tm.AddRule(Utf8ToWide(name), foundHost->id, ttype, static_cast<int>(localPort),
                        Utf8ToWide(remoteHost), static_cast<int>(remotePort), autoStart, &newId)) {
            return Fail("Error: failed to save tunnel rule.");
        }
        const bool synced = SyncGuiAfterWrite("tunnels", "MCP: Tunnel added (" + name + ")");
        return { "Successfully added tunnel '" + name + "' with ID: " + WideToUtf8(newId) +
                 (synced ? " (GUI synced)" : ""), false };
    }

    const std::string id = Trim(args["id"].as_string());
    a.detail = "id=" + id;
    if (id.empty()) return Fail("Error: 'id' is required.");
    const TunnelRule* rule = nullptr;
    for (const auto& r : tm.Rules()) {
        if (r.id == Utf8ToWide(id)) { rule = &r; break; }
    }
    if (!rule) return Fail("Error: tunnel with ID '" + id + "' not found.");

    if (action == "remove") {
        if (cfg.mcpApproval &&
            !AskApproval("ft_tunnel remove", WideToUtf8(rule->hostDisplay),
                         "Tunel kurali silinecek:\n" + WideToUtf8(rule->name) + "\nID: " + id)) {
            return Deny(a, "Kullanici tunel silmeyi onaylamadi.");
        }
        tm.DeleteRule(Utf8ToWide(id));
        const bool synced = SyncGuiAfterWrite("tunnels", "MCP: Tunnel removed");
        return { "Tunnel '" + id + "' removed." + (synced ? " (GUI synced)" : ""), false };
    }

    if (action == "start") {
        if (!ExecAllowed(cfg)) {
            return Deny(a, "Starting a tunnel requires ft_exec permission and non-read-only mode.");
        }
        if (cfg.mcpApproval &&
            !AskApproval("ft_tunnel start", WideToUtf8(rule->hostDisplay),
                         "SSH tuneli baslatilacak:\n" + WideToUtf8(rule->name) + " (ID: " + id + ")")) {
            return Deny(a, "Kullanici tunel baslatmayi onaylamadi.");
        }
        json::Value req = json::Value::Object();
        req["action"] = "tunnel";
        req["sub_action"] = "start";
        req["id"] = id;
        json::Value resp;
        std::string err;
        if (!McpBridge::CallGui(req, resp, err)) return Fail("Error: " + err);
        if (!resp["success"].as_bool()) return Fail("Error from GUI: " + resp["error"].as_string());
        return { "Tunnel '" + id + "' started (pid=" + std::to_string(resp["pid"].as_int()) + ").", false };
    }

    // stop
    if (cfg.mcpApproval &&
        !AskApproval("ft_tunnel stop", WideToUtf8(rule->hostDisplay),
                     "SSH tuneli durdurulacak:\n" + WideToUtf8(rule->name) + " (ID: " + id + ")")) {
        return Deny(a, "Kullanici tunel durdurmayi onaylamadi.");
    }
    json::Value req = json::Value::Object();
    req["action"] = "tunnel";
    req["sub_action"] = "stop";
    req["id"] = id;
    json::Value resp;
    std::string err;
    if (!McpBridge::CallGuiIfRunning(req, resp, err)) {
        return { "FullTerminal GUI is not running; no active tunnel process for '" + id + "'.", false };
    }
    if (!resp["success"].as_bool()) return Fail("Error from GUI: " + resp["error"].as_string());
    return { "Tunnel '" + id + "' stopped.", false };
}

ToolResult HandleFtDb(const json::Value& args, const Settings& cfg, AuditRec& a) {
    const std::string action = Lower(Trim(args["action"].as_string()));
    a.action = action;

    std::vector<db::Profile> profiles;
    std::wstring loadErr;
    if (!db::LoadProfiles(DataDir(), profiles, loadErr) && !loadErr.empty()) {
        return Fail("Error loading database profiles: " + WideToUtf8(loadErr));
    }

    auto findProfile = [&](const std::string& spec) -> db::Profile* {
        if (spec.empty()) return nullptr;
        const std::wstring wspec = Utf8ToWide(spec);
        for (auto& p : profiles) {
            if (p.id == wspec) return &p;
        }
        for (auto& p : profiles) {
            if (_wcsicmp(p.name.c_str(), wspec.c_str()) == 0) return &p;
        }
        return nullptr;
    };

    auto parseEngine = [](const std::string& s, db::Engine& out, int& defPort) -> bool {
        const std::string low = Lower(Trim(s));
        if (low == "sqlite" || low == "sqlite3") { out = db::Engine::SQLite; defPort = 0; return true; }
        if (low == "postgresql" || low == "postgres" || low == "pg") { out = db::Engine::PostgreSQL; defPort = 5432; return true; }
        if (low == "mysql" || low == "mariadb") { out = db::Engine::MySQL; defPort = 3306; return true; }
        if (low == "sqlserver" || low == "mssql") { out = db::Engine::SqlServer; defPort = 1433; return true; }
        if (low == "oracle") { out = db::Engine::Oracle; defPort = 1521; return true; }
        if (low == "odbc") { out = db::Engine::Odbc; defPort = 0; return true; }
        return false;
    };

    auto tlsName = [](const db::Profile& p) -> const char* {
        if (!p.encrypt) return "disabled";
        if (!p.requireTls) return "auto";
        return p.trustCertificate ? "require" : "verify_ca";
    };

    auto applyTls = [](db::Profile& p, const std::string& tls, std::string& err) -> bool {
        const std::string low = Lower(Trim(tls));
        if (low == "auto" || low == "prefer") { p.encrypt = true; p.requireTls = false; p.trustCertificate = false; return true; }
        if (low == "disabled" || low == "disable" || low == "off") { p.encrypt = false; p.requireTls = false; p.trustCertificate = false; return true; }
        if (low == "require" || low == "self-signed") { p.encrypt = true; p.requireTls = true; p.trustCertificate = true; return true; }
        if (low == "verify_ca" || low == "verify-ca") { p.encrypt = true; p.requireTls = true; p.trustCertificate = false; return true; }
        err = "invalid tls mode '" + tls + "' (valid: auto, disabled, require, verify_ca).";
        return false;
    };

    struct BackendGuard {
        std::unique_ptr<db::Backend> b;
        bool open = false;
        ~BackendGuard() {
            if (b && open) {
                try {
                    db::Request d;
                    d.action = db::Action::Disconnect;
                    b->Run(d);
                } catch (...) {}
            }
        }
    };

    if (action == "list_profiles") {
        std::ostringstream oss;
        oss << "=== FullTerminal Database Profiles ===\n";
        for (const auto& p : profiles) {
            const bool hasPw = !p.password.empty() || p.secretLocked;
            oss << "- ID: " << WideToUtf8(p.id)
                << " | " << WideToUtf8(p.name)
                << " | engine=" << WideToUtf8(db::EngineName(p.engine));
            if (p.engine != db::Engine::SQLite && !p.host.empty()) {
                oss << " | host=" << WideToUtf8(p.host) << ":" << p.port;
            }
            if (!p.database.empty()) oss << " | db=" << WideToUtf8(p.database);
            if (!p.user.empty()) oss << " | user=" << WideToUtf8(p.user);
            oss << " | read_only=" << (p.readOnly ? "yes" : "no")
                << " | tls=" << tlsName(p)
                << " | has_password=" << (hasPw ? "yes" : "no");
            if (p.secretLocked) oss << " | secret_locked=yes";
            oss << "\n";
        }
        if (profiles.empty()) oss << "(No database profiles configured)\n";
        return { oss.str(), false };
    }

    auto openBackendForSpec = [&](const std::string& spec, db::Profile& outProf, BackendGuard& guard,
                                  db::Result& openRes, std::string& outErr) -> bool {
        if (spec.empty()) { outErr = "'id' (profile ID or name) is required."; return false; }
        db::Profile* p = findProfile(spec);
        if (!p) { outErr = "database profile '" + spec + "' not found."; return false; }
        if (p->secretLocked && p->password.empty()) {
            outErr = "database password cannot be decrypted under the current OS user; update the profile password first.";
            return false;
        }
        outProf = *p;
        guard.b = db::MakeBackend(outProf.engine);
        if (!guard.b) { outErr = "failed to create database backend."; return false; }
        openRes = guard.b->Open(outProf);
        if (!openRes.error.empty()) {
            outErr = WideToUtf8(openRes.error);
            return false;
        }
        guard.open = true;
        return true;
    };

    if (action == "test_connection") {
        const std::string spec = Trim(args["id"].as_string());
        a.detail = "id=" + spec;
        db::Profile prof;
        BackendGuard guard;
        db::Result openRes;
        std::string err;
        if (!openBackendForSpec(spec, prof, guard, openRes, err)) {
            return Fail("Connection failed: " + err);
        }
        std::ostringstream oss;
        oss << "Connected successfully to '" << WideToUtf8(prof.name)
            << "' (" << WideToUtf8(db::EngineName(prof.engine)) << ")";
        if (!openRes.connectedDatabase.empty()) {
            oss << " | database=" << WideToUtf8(openRes.connectedDatabase);
        }
        if (!openRes.information.empty()) {
            oss << " | info=" << WideToUtf8(openRes.information);
        }
        return { oss.str(), false };
    }

    if (action == "list_tables") {
        const std::string spec = Trim(args["id"].as_string());
        const std::string filter = Lower(Trim(args["filter"].as_string()));
        a.detail = "id=" + spec + " filter=" + filter;
        db::Profile prof;
        BackendGuard guard;
        db::Result openRes;
        std::string err;
        if (!openBackendForSpec(spec, prof, guard, openRes, err)) {
            return Fail("Connection failed: " + err);
        }
        db::Request req;
        req.action = db::Action::Catalog;
        const db::Result cat = guard.b->Run(req);
        if (!cat.error.empty()) return Fail("Catalog error: " + WideToUtf8(cat.error));

        std::ostringstream oss;
        oss << "=== Catalog: " << WideToUtf8(prof.name) << " ===\n";
        if (!cat.databases.empty()) {
            oss << "Databases:";
            for (const auto& d : cat.databases) oss << " " << WideToUtf8(d);
            oss << "\n";
        }
        if (!cat.schemas.empty()) {
            oss << "Schemas:";
            for (const auto& s : cat.schemas) oss << " " << WideToUtf8(s);
            oss << "\n";
        }
        oss << "Tables:\n";
        int shown = 0;
        for (const auto& t : cat.tables) {
            const std::string full = (t.schema.empty() ? "" : (WideToUtf8(t.schema) + ".")) + WideToUtf8(t.name);
            if (!filter.empty() && Lower(full).find(filter) == std::string::npos) continue;
            oss << "- " << full;
            if (!t.type.empty()) oss << " (" << WideToUtf8(t.type) << ")";
            oss << "\n";
            ++shown;
        }
        if (shown == 0) oss << "(No matching tables)\n";
        const ExecResult guarded = AgentlessExecutor::ApplyContextGuard(oss.str(), 0, 100, 4000);
        return { guarded.output, false };
    }

    if (action == "describe_table") {
        const std::string spec = Trim(args["id"].as_string());
        const std::string tableName = Trim(args["table"].as_string());
        std::string schemaName = Trim(args["schema"].as_string());
        std::string catalogName = Trim(args["catalog"].as_string());
        a.detail = "id=" + spec + " table=" + tableName;
        if (tableName.empty()) return Fail("Error: 'table' is required for describe_table.");

        db::Profile prof;
        BackendGuard guard;
        db::Result openRes;
        std::string err;
        if (!openBackendForSpec(spec, prof, guard, openRes, err)) {
            return Fail("Connection failed: " + err);
        }
        if (schemaName.empty() && catalogName.empty()) {
            if (prof.engine == db::Engine::PostgreSQL) schemaName = "public";
            else if (prof.engine == db::Engine::SqlServer) schemaName = "dbo";
            else if (prof.engine == db::Engine::MySQL) catalogName = WideToUtf8(prof.database);
        }

        db::Request req;
        req.action = db::Action::Describe;
        req.table.catalog = Utf8ToWide(catalogName);
        req.table.schema = Utf8ToWide(schemaName);
        req.table.name = Utf8ToWide(tableName);
        req.table.type = L"TABLE";
        const db::Result res = guard.b->Run(req);
        if (!res.error.empty()) return Fail("Describe error: " + WideToUtf8(res.error));

        std::ostringstream oss;
        oss << "=== Table: " << (schemaName.empty() ? "" : (schemaName + ".")) << tableName << " ===\n";
        if (res.sets.empty() || res.sets[0].columns.empty()) {
            oss << "(No column metadata returned)\n";
        } else {
            for (const auto& c : res.sets[0].columns) {
                oss << "- " << WideToUtf8(c.name) << " : " << WideToUtf8(c.type)
                    << (c.primaryKey ? " [PK]" : "")
                    << (c.nullable ? " NULL" : " NOT NULL")
                    << (c.generated ? " AUTO" : "") << "\n";
            }
        }
        return { oss.str(), false };
    }

    if (action != "add_profile" && action != "update_profile" && action != "remove_profile" && action != "query") {
        return Fail("Error: Unknown ft_db action '" + action + "'.");
    }
    if (cfg.mcpReadOnly) {
        return Deny(a, "Veritabani degisikligi ve SQL sorgulari salt okunur modda kapali (Ayarlar > MCP > Salt okunur mod).");
    }

    if (action == "add_profile") {
        const std::string name = SingleLineField(args["name"].as_string());
        const std::string engStr = Trim(args["engine"].as_string("postgresql"));
        if (name.empty()) return Fail("Error: 'name' is required for add_profile.");

        db::Profile prof;
        int defPort = 5432;
        if (!parseEngine(engStr, prof.engine, defPort)) {
            return Fail("Error: unknown engine '" + engStr + "' (valid: sqlite, postgresql, mysql, sqlserver, oracle, odbc).");
        }
        prof.id = Inventory::NewId();
        prof.name = Utf8ToWide(name);
        prof.host = Utf8ToWide(Trim(args["host"].as_string(prof.engine == db::Engine::SQLite ? "" : "localhost")));
        if (args.has("port") && args["port"].is_number()) {
            const int64_t pt = args["port"].as_int(defPort);
            if (pt < 0 || pt > 65535) return Fail("Error: port must be between 0 and 65535.");
            prof.port = static_cast<int>(pt);
        } else {
            prof.port = defPort;
        }
        prof.database = Utf8ToWide(Trim(args["database"].as_string()));
        prof.user = Utf8ToWide(Trim(args["user"].as_string()));
        if (args.has("password") && !args["password"].as_string().empty()) {
            prof.password = Utf8ToWide(args["password"].as_string());
        }
        prof.readOnly = args["read_only"].as_bool(false);
        prof.integrated = args["integrated"].as_bool(false);
        prof.caFile = Utf8ToWide(Trim(args["ca_file"].as_string()));
        prof.driver = Utf8ToWide(Trim(args["driver"].as_string()));
        prof.dsn = Utf8ToWide(Trim(args["dsn"].as_string()));
        if (args.has("tls") && !Trim(args["tls"].as_string()).empty()) {
            std::string terr;
            if (!applyTls(prof, args["tls"].as_string(), terr)) return Fail("Error: " + terr);
        }

        a.detail = "name=" + name + " engine=" + engStr + " host=" + WideToUtf8(prof.host);
        if (cfg.mcpApproval &&
            !AskApproval("ft_db add_profile", "-",
                         "Veritabani profili eklenecek:\nAd: " + name +
                         "\nMotor: " + WideToUtf8(db::EngineName(prof.engine)) +
                         (prof.host.empty() ? "" : ("\nHost: " + WideToUtf8(prof.host) + ":" + std::to_string(prof.port))) +
                         "\nVeritabani: " + WideToUtf8(prof.database) +
                         "\nKullanici: " + WideToUtf8(prof.user))) {
            return Deny(a, "Kullanici veritabani profili eklemeyi onaylamadi.");
        }

        const std::string newId = WideToUtf8(prof.id);
        profiles.push_back(std::move(prof));
        std::wstring saveErr;
        if (!db::SaveProfiles(DataDir(), profiles, saveErr)) {
            return Fail("Error saving database profiles: " + WideToUtf8(saveErr));
        }
        const bool synced = SyncGuiAfterWrite("databases", "MCP: DB profile added (" + name + ")");
        return { "Successfully added database profile '" + name + "' with ID: " + newId +
                 (synced ? " (GUI synced)" : ""), false };
    }

    if (action == "update_profile") {
        const std::string spec = Trim(args["id"].as_string());
        a.detail = "id=" + spec;
        if (spec.empty()) return Fail("Error: 'id' is required for update_profile.");
        db::Profile* existing = findProfile(spec);
        if (!existing) return Fail("Error: database profile '" + spec + "' not found.");

        db::Profile cand = *existing;
        if (args.has("name")) {
            const std::string nm = SingleLineField(args["name"].as_string());
            if (nm.empty()) return Fail("Error: 'name' cannot be empty.");
            cand.name = Utf8ToWide(nm);
        }
        if (args.has("engine") && !Trim(args["engine"].as_string()).empty()) {
            int defPort = cand.port;
            if (!parseEngine(args["engine"].as_string(), cand.engine, defPort)) {
                return Fail("Error: unknown engine '" + args["engine"].as_string() + "'.");
            }
        }
        if (args.has("host")) cand.host = Utf8ToWide(Trim(args["host"].as_string()));
        if (args.has("port") && args["port"].is_number()) {
            const int64_t pt = args["port"].as_int(cand.port);
            if (pt < 0 || pt > 65535) return Fail("Error: port must be between 0 and 65535.");
            cand.port = static_cast<int>(pt);
        }
        if (args.has("database")) cand.database = Utf8ToWide(Trim(args["database"].as_string()));
        if (args.has("user")) cand.user = Utf8ToWide(Trim(args["user"].as_string()));
        if (args.has("read_only") && args["read_only"].is_bool()) cand.readOnly = args["read_only"].as_bool();
        if (args.has("integrated") && args["integrated"].is_bool()) cand.integrated = args["integrated"].as_bool();
        if (args.has("ca_file")) cand.caFile = Utf8ToWide(Trim(args["ca_file"].as_string()));
        if (args.has("driver")) cand.driver = Utf8ToWide(Trim(args["driver"].as_string()));
        if (args.has("dsn")) cand.dsn = Utf8ToWide(Trim(args["dsn"].as_string()));
        if (args.has("tls") && !Trim(args["tls"].as_string()).empty()) {
            std::string terr;
            if (!applyTls(cand, args["tls"].as_string(), terr)) return Fail("Error: " + terr);
        }
        if (args["clear_password"].as_bool(false)) {
            cand.password.clear();
            cand.protectedPassword.clear();
            cand.secretLocked = false;
        }
        if (args.has("password") && !args["password"].as_string().empty()) {
            cand.password = Utf8ToWide(args["password"].as_string());
            cand.protectedPassword.clear();
            cand.secretLocked = false;
        }

        if (cfg.mcpApproval &&
            !AskApproval("ft_db update_profile", "-",
                         "Veritabani profili guncellenecek:\nID: " + WideToUtf8(cand.id) +
                         "\nAd: " + WideToUtf8(cand.name))) {
            return Deny(a, "Kullanici veritabani profili guncellemeyi onaylamadi.");
        }

        *existing = std::move(cand);
        std::wstring saveErr;
        if (!db::SaveProfiles(DataDir(), profiles, saveErr)) {
            return Fail("Error saving database profiles: " + WideToUtf8(saveErr));
        }
        const bool synced = SyncGuiAfterWrite("databases", "MCP: DB profile updated (" + WideToUtf8(existing->name) + ")");
        return { "Successfully updated database profile '" + WideToUtf8(existing->name) + "'." +
                 (synced ? " (GUI synced)" : ""), false };
    }

    if (action == "remove_profile") {
        const std::string spec = Trim(args["id"].as_string());
        a.detail = "id=" + spec;
        if (spec.empty()) return Fail("Error: 'id' is required for remove_profile.");
        db::Profile* existing = findProfile(spec);
        if (!existing) return Fail("Error: database profile '" + spec + "' not found.");

        const std::wstring targetId = existing->id;
        const std::string targetName = WideToUtf8(existing->name);
        if (cfg.mcpApproval &&
            !AskApproval("ft_db remove_profile", "-",
                         "Veritabani profili silinecek:\n" + targetName + "\nID: " + WideToUtf8(targetId))) {
            return Deny(a, "Kullanici veritabani profili silmeyi onaylamadi.");
        }

        std::erase_if(profiles, [&](const db::Profile& p) { return p.id == targetId; });
        std::wstring saveErr;
        if (!db::SaveProfiles(DataDir(), profiles, saveErr)) {
            return Fail("Error saving database profiles: " + WideToUtf8(saveErr));
        }
        const bool synced = SyncGuiAfterWrite("databases", "MCP: DB profile removed");
        return { "Database profile '" + targetName + "' removed." + (synced ? " (GUI synced)" : ""), false };
    }

    // query
    const std::string spec = Trim(args["id"].as_string());
    const std::string sql = args["sql"].as_string();
    const int64_t rowLimit = std::clamp<int64_t>(args["row_limit"].as_int(100), 1, 1000);
    a.system = spec;
    a.detail = "id=" + spec + " sql=" + OneLine(sql);

    if (spec.empty() || Trim(sql).empty()) {
        return Fail("Error: 'id' and 'sql' are required for query.");
    }
    if (!ExecAllowed(cfg)) {
        return Deny(a, "SQL query requires ft_exec permission and non-read-only mode.");
    }

    db::Profile* foundCheck = findProfile(spec);
    if (!foundCheck) return Fail("Error: database profile '" + spec + "' not found.");

    if (cfg.mcpApproval &&
        !AskApproval("ft_db query", WideToUtf8(foundCheck->name),
                     "SQL calistirilacak:\n" + Clip(sql, 400))) {
        return Deny(a, "Kullanici SQL sorgusunu onaylamadi.");
    }

    db::Profile prof;
    BackendGuard guard;
    db::Result openRes;
    std::string err;
    if (!openBackendForSpec(spec, prof, guard, openRes, err)) {
        return Fail("Connection failed: " + err);
    }

    db::Request req;
    req.action = db::Action::Query;
    req.sql = Utf8ToWide(sql);
    req.rowLimit = static_cast<int>(rowLimit);
    const db::Result res = guard.b->Run(req);
    if (!res.error.empty()) {
        return Fail("SQL error: " + WideToUtf8(res.error));
    }

    std::ostringstream oss;
    oss << "Query executed on '" << WideToUtf8(prof.name) << "' ("
        << std::fixed << std::setprecision(1) << res.milliseconds << " ms)\n";
    if (!res.information.empty()) oss << WideToUtf8(res.information) << "\n";

    for (size_t si = 0; si < res.sets.size(); ++si) {
        const auto& set = res.sets[si];
        if (res.sets.size() > 1) oss << "\n--- Result Set #" << (si + 1) << " ---\n";
        if (set.columns.empty()) {
            if (set.affected >= 0) oss << "Rows affected: " << set.affected << "\n";
            continue;
        }
        for (size_t c = 0; c < set.columns.size(); ++c) {
            if (c > 0) oss << " | ";
            oss << WideToUtf8(set.columns[c].name);
        }
        oss << "\n" << std::string(40, '-') << "\n";
        for (const auto& row : set.rows) {
            for (size_t c = 0; c < row.size(); ++c) {
                if (c > 0) oss << " | ";
                if (row[c].binary) oss << "(binary)";
                else if (!row[c].text.has_value()) oss << "NULL";
                else oss << OneLine(WideToUtf8(*row[c].text));
            }
            oss << "\n";
        }
        if (set.limited) oss << "(Result set limited to " << rowLimit << " rows)\n";
        if (set.affected >= 0) oss << "Rows affected: " << set.affected << "\n";
    }
    if (res.sets.empty()) oss << "(Statement completed)\n";

    const ExecResult guarded = AgentlessExecutor::ApplyContextGuard(oss.str(), 0, 60, 3500);
    return { guarded.output, false };
}

ToolResult HandleFtWorkspace(const json::Value& args, const Settings& cfg, AuditRec& a) {
    const std::string action = Lower(Trim(args["action"].as_string()));
    a.action = action;

    if (action == "focus_pane") {
        const int64_t tabId = args["tab_id"].as_int(-1);
        const int64_t paneId = args["pane_id"].as_int(0);
        a.detail = "tab=" + std::to_string(tabId) + " pane=" + std::to_string(paneId);

        json::Value req = json::Value::Object();
        req["action"] = "workspace";
        req["sub_action"] = "focus";
        req["tab_id"] = tabId;
        req["pane_id"] = paneId;
        json::Value resp;
        std::string err;
        if (!McpBridge::CallGui(req, resp, err)) return Fail("Error: " + err);
        if (!resp["success"].as_bool()) return Fail("Error from GUI: " + resp["error"].as_string());
        return { "Focused Tab " + std::to_string(resp["tab_id"].as_int()) +
                 " Pane #" + std::to_string(resp["pane_id"].as_int()) + ".", false };
    }

    if (action != "open_tab" && action != "navigate") {
        return Fail("Error: Unknown ft_workspace action '" + action + "'. Valid: open_tab, focus_pane, navigate.");
    }
    if (cfg.mcpReadOnly) {
        return Deny(a, "Calisma alani eylemleri salt okunur modda kapali (Ayarlar > MCP > Salt okunur mod).");
    }

    if (action == "navigate") {
        const std::string view = Lower(Trim(args["view"].as_string()));
        const std::string toast = SingleLineField(args["toast"].as_string());
        a.detail = "view=" + view;
        if (view.empty()) return Fail("Error: 'view' is required for navigate.");

        if (cfg.mcpApproval &&
            !AskApproval("ft_workspace navigate", "GUI",
                         "FullTerminal ekrani degistirilecek: " + view)) {
            return Deny(a, "Kullanici ekran gecisini onaylamadi.");
        }

        json::Value req = json::Value::Object();
        req["action"] = "workspace";
        req["sub_action"] = "navigate";
        req["view"] = view;
        if (!toast.empty()) req["toast"] = toast;
        json::Value resp;
        std::string err;
        if (!McpBridge::CallGui(req, resp, err)) return Fail("Error: " + err);
        if (!resp["success"].as_bool()) return Fail("Error from GUI: " + resp["error"].as_string());
        return { "Navigated GUI to '" + view + "'.", false };
    }

    // open_tab
    const std::string kind = Lower(Trim(args["kind"].as_string("shell")));
    const std::string host = Trim(args["host"].as_string());
    const std::string profile = Trim(args["profile"].as_string());
    const std::string system = Trim(args["system"].as_string());
    const std::string command = args["command"].as_string();
    a.detail = "kind=" + kind + (!host.empty() ? (" host=" + host) : "") +
               (!profile.empty() ? (" profile=" + profile) : "");

    if (kind != "sftp" && kind != "database" && !ExecAllowed(cfg)) {
        return Deny(a, "Opening shell/ssh/k8s tabs requires ft_exec permission and non-read-only mode.");
    }

    if (cfg.mcpApproval &&
        !AskApproval("ft_workspace open_tab", kind,
                     "FullTerminal GUI'de yeni sekme acilacak:\nTur: " + kind +
                     (!host.empty() ? ("\nHost: " + host) : "") +
                     (!profile.empty() ? ("\nProfil: " + profile) : "") +
                     (!system.empty() ? ("\nSistem: " + system) : ""))) {
        return Deny(a, "Kullanici sekme acmayi onaylamadi.");
    }

    json::Value req = json::Value::Object();
    req["action"] = "workspace";
    req["sub_action"] = "open_tab";
    req["kind"] = kind;
    if (!host.empty()) req["host"] = host;
    if (!profile.empty()) req["profile"] = profile;
    if (!system.empty()) req["system"] = system;
    if (!command.empty()) req["command"] = command;
    json::Value resp;
    std::string err;
    if (!McpBridge::CallGui(req, resp, err)) return Fail("Error: " + err);
    if (!resp["success"].as_bool()) return Fail("Error from GUI: " + resp["error"].as_string());
    return { "Opened '" + kind + "' tab (Tab " + std::to_string(resp["tab_id"].as_int()) +
             ", title='" + resp["title"].as_string() + "').", false };
}

// ------------------------------------------------------------- ft_pane_*

ToolResult HandleFtPaneList(const json::Value& args, AuditRec& a) {
    (void)args;
    a.action = "list";
    json::Value req = json::Value::Object();
    req["action"] = "list";
    json::Value resp;
    std::string err;
    if (!McpBridge::CallGui(req, resp, err)) {
        return Fail("Error: " + err);
    }
    if (!resp["success"].as_bool()) {
        return Fail("Error from GUI: " + resp["error"].as_string());
    }

    std::ostringstream oss;
    oss << "=== FullTerminal GUI Active Panes ===\n";
    const int64_t actTab = resp["active_tab"].as_int(0);
    const int64_t actPane = resp["active_pane"].as_int(0);
    oss << "Active Tab: " << actTab << " | Active Pane: " << actPane << "\n\n";

    const json::Value& tabs = resp["tabs"];
    if (tabs.is_array()) {
        for (const auto& t : tabs.arrVal) {
            const int64_t tid = t["tab_id"].as_int();
            const bool isAct = t["is_active"].as_bool();
            const std::string title = t["title"].as_string();
            oss << "[Tab " << tid << "] " << title << (isAct ? " (ACTIVE)" : "") << "\n";

            const json::Value& panes = t["panes"];
            if (panes.is_array()) {
                for (const auto& p : panes.arrVal) {
                    const int64_t pid = p["pane_id"].as_int();
                    const bool isFoc = p["is_focused"].as_bool();
                    const std::string pTitle = p["title"].as_string();
                    const std::string prof = p["profile"].as_string();
                    const bool alive = p["alive"].as_bool();
                    const auto& as = p["agent_status"];
                    const std::string state = as["state"].as_string();
                    const std::string kind = as["kind"].as_string();

                    oss << "  ├─ Pane #" << pid << (isFoc ? " [FOCUSED]" : "")
                        << " | Title: '" << pTitle << "' | Shell: " << prof
                        << " | Alive: " << (alive ? "yes" : "no") << "\n";
                    oss << "  │  Agent State: " << state;
                    if (kind != "unknown") oss << " (kind: " << kind << ")";
                    if (!as["rule_id"].as_string().empty()) oss << " [rule: " << as["rule_id"].as_string() << "]";
                    oss << "\n";
                }
            }
            oss << "\n";
        }
    }
    return { oss.str(), false };
}

ToolResult HandleFtPaneSplit(const json::Value& args, const Settings& cfg, AuditRec& a) {
    const std::string dir = args["direction"].as_string("vertical");
    const std::string system = args["system"].as_string();
    const std::string cmd = args["command"].as_string();
    const int64_t tabId = args["tab_id"].as_int(-1);

    a.action = "split";
    a.system = system;
    a.detail = "dir=" + dir + " cmd=" + cmd;

    if (!ExecAllowed(cfg)) {
        return Deny(a, cfg.mcpReadOnly
            ? "ft_pane_split salt okunur modda kapali (Ayarlar > MCP > Salt okunur mod)."
            : "ft_pane_split izni kapali (Ayarlar > MCP > Arac izinleri > ft_exec).");
    }

    if (cfg.mcpApproval && !AskApproval("ft_pane_split", system.empty() ? "local" : system,
                                        "Panel bolunecek (" + dir + "):\nKomut: " + cmd)) {
        return Deny(a, "Kullanici panel bolmeyi onaylamadi.");
    }

    json::Value req = json::Value::Object();
    req["action"] = "split";
    req["direction"] = dir;
    req["system"] = system;
    req["command"] = cmd;
    req["tab_id"] = tabId;

    json::Value resp;
    std::string err;
    if (!McpBridge::CallGui(req, resp, err)) {
        return Fail("Error: " + err);
    }
    if (!resp["success"].as_bool()) {
        return Fail("Error from GUI: " + resp["error"].as_string());
    }

    std::ostringstream oss;
    oss << "Successfully split terminal pane in FullTerminal GUI.\n";
    oss << "Tab ID: " << resp["tab_id"].as_int() << "\n";
    oss << "New Pane ID: " << resp["pane_id"].as_int() << "\n";
    oss << "Direction: " << resp["direction"].as_string() << "\n";
    oss << "System: " << resp["system"].as_string() << "\n";
    oss << "Title: " << resp["title"].as_string() << "\n";
    if (!cmd.empty()) {
        oss << "Initial command started: " << cmd << "\n";
    }
    return { oss.str(), false };
}

ToolResult HandleFtPanePrompt(const json::Value& args, const Settings& cfg, AuditRec& a) {
    const std::string input = args["input"].as_string();
    const int64_t paneId = args["pane_id"].as_int(0);
    const int64_t tabId = args["tab_id"].as_int(-1);
    const bool appendNewline = args.has("append_newline") ? args["append_newline"].as_bool(true) : true;

    a.action = "prompt";
    a.detail = "pane=" + std::to_string(paneId) + " input=" + input;

    if (input.empty()) {
        return Fail("Error: 'input' parameter is required.");
    }
    if (!ExecAllowed(cfg)) {
        return Deny(a, cfg.mcpReadOnly
            ? "ft_pane_prompt salt okunur modda kapali (Ayarlar > MCP > Salt okunur mod)."
            : "ft_pane_prompt izni kapali (Ayarlar > MCP > Arac izinleri > ft_exec).");
    }

    if (cfg.mcpApproval && !AskApproval("ft_pane_prompt", "Pane #" + std::to_string(paneId),
                                        "Pane #" + std::to_string(paneId) + " giris gonderilecek:\n" + input)) {
        return Deny(a, "Kullanici komut gondermeyi onaylamadi.");
    }

    json::Value req = json::Value::Object();
    req["action"] = "prompt";
    req["input"] = input;
    req["pane_id"] = paneId;
    req["tab_id"] = tabId;
    req["append_newline"] = appendNewline;

    json::Value resp;
    std::string err;
    if (!McpBridge::CallGui(req, resp, err)) {
        return Fail("Error: " + err);
    }
    if (!resp["success"].as_bool()) {
        return Fail("Error from GUI: " + resp["error"].as_string());
    }

    std::ostringstream oss;
    oss << "Successfully sent " << resp["bytes_written"].as_int() << " bytes to Tab "
        << resp["tab_id"].as_int() << " Pane #" << resp["pane_id"].as_int() << ".";
    return { oss.str(), false };
}

ToolResult HandleFtPaneRead(const json::Value& args, AuditRec& a) {
    const int64_t paneId = args["pane_id"].as_int(0);
    const int64_t tabId = args["tab_id"].as_int(-1);
    const int64_t tailLines = std::clamp<int64_t>(args["tail_lines"].as_int(25), 1, 500);

    a.action = "read";
    a.detail = "pane=" + std::to_string(paneId) + " lines=" + std::to_string(tailLines);

    json::Value req = json::Value::Object();
    req["action"] = "read";
    req["pane_id"] = paneId;
    req["tab_id"] = tabId;
    req["tail_lines"] = tailLines;

    json::Value resp;
    std::string err;
    if (!McpBridge::CallGui(req, resp, err)) {
        return Fail("Error: " + err);
    }
    if (!resp["success"].as_bool()) {
        return Fail("Error from GUI: " + resp["error"].as_string());
    }

    const auto& as = resp["agent_status"];
    const std::string state = as["state"].as_string();
    const std::string kind = as["kind"].as_string();
    const std::string ruleId = as["rule_id"].as_string();
    const std::string pat = as["matched_pattern"].as_string();

    std::ostringstream oss;
    oss << "=== Pane #" << resp["pane_id"].as_int() << " ('" << resp["title"].as_string() << "') ===\n";
    oss << "[Agent State: " << state;
    if (kind != "unknown") oss << " | Kind: " << kind;
    if (!ruleId.empty()) oss << " | Rule: " << ruleId;
    if (!pat.empty()) oss << " | Pattern: '" << pat << "'";
    oss << " | Alive: " << (resp["alive"].as_bool() ? "yes" : "no");
    if (resp["exited"].as_bool()) oss << " (exited with " << resp["exit_code"].as_int() << ")";
    oss << "]\n";
    oss << std::string(60, '-') << "\n";
    oss << resp["text"].as_string() << "\n";
    return { oss.str(), false };
}

ToolResult HandleFtPaneWait(const json::Value& args, AuditRec& a) {
    const int64_t paneId = args["pane_id"].as_int(0);
    const int64_t tabId = args["tab_id"].as_int(-1);
    std::string targetState = Lower(args["target_state"].as_string("idle"));
    int64_t timeoutMs = std::clamp<int64_t>(args["timeout_ms"].as_int(30000), 500, 300000);
    const int64_t pollMs = std::clamp<int64_t>(args["poll_interval_ms"].as_int(250), 50, 5000);

    a.action = "wait";
    a.detail = "pane=" + std::to_string(paneId) + " target=" + targetState + " timeout=" + std::to_string(timeoutMs);

    json::Value readReq = json::Value::Object();
    readReq["action"] = "read";
    readReq["pane_id"] = paneId;
    readReq["tab_id"] = tabId;
    readReq["tail_lines"] = 25;

    const auto startTime = std::chrono::steady_clock::now();
    json::Value lastResp;
    std::string lastState = "unknown";

    while (true) {
        json::Value resp;
        std::string err;
        if (!McpBridge::CallGui(readReq, resp, err)) {
            return Fail("Error during pane wait: " + err);
        }
        if (!resp["success"].as_bool()) {
            return Fail("Error from GUI during pane wait: " + resp["error"].as_string());
        }

        lastResp = resp;
        const auto& as = resp["agent_status"];
        lastState = Lower(as["state"].as_string());
        const bool alive = resp["alive"].as_bool();
        const bool exited = resp["exited"].as_bool();

        bool conditionMet = false;
        if (targetState == "blocked" && lastState == "blocked") {
            conditionMet = true;
        } else if (targetState == "idle" && (lastState == "idle" || exited || !alive)) {
            conditionMet = true;
        } else if (targetState == "working" && lastState == "working") {
            conditionMet = true;
        } else if (targetState == "exited" && (exited || !alive)) {
            conditionMet = true;
        } else if (targetState == "any_agent" && lastState != "unknown") {
            conditionMet = true;
        }

        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - startTime).count();

        if (conditionMet) {
            std::ostringstream oss;
            oss << "Condition satisfied: Pane #" << resp["pane_id"].as_int()
                << " reached state '" << lastState << "' in " << elapsed << " ms.\n";
            oss << "Agent Kind: " << as["kind"].as_string();
            if (!as["rule_id"].as_string().empty()) oss << " | Rule: " << as["rule_id"].as_string();
            if (!as["matched_pattern"].as_string().empty()) oss << " | Pattern: '" << as["matched_pattern"].as_string() << "'";
            oss << "\n\n=== Latest Screen Output ===\n" << resp["text"].as_string() << "\n";
            return { oss.str(), false };
        }

        if (elapsed >= timeoutMs) {
            std::ostringstream oss;
            oss << "Timeout (" << timeoutMs << " ms) reached while waiting for Pane #"
                << (paneId <= 0 ? 0 : paneId) << " to enter state '" << targetState << "'.\n";
            oss << "Current state: " << lastState << " (alive: " << (alive ? "yes" : "no") << ")\n\n";
            oss << "=== Latest Screen Output ===\n" << lastResp["text"].as_string() << "\n";
            return { oss.str(), true };
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(pollMs));
    }
}

ToolResult HandleFtSwarmSpawn(const json::Value& args, const Settings& cfg, AuditRec& a) {
    std::string preset = "pair_programming";
    if (args.has("preset") && args["preset"].is_string()) {
        preset = args["preset"].as_string();
    }

    a.action = "swarm";
    a.system = "local";
    a.detail = "preset=" + preset;

    if (!ExecAllowed(cfg)) {
        return Deny(a, cfg.mcpReadOnly
            ? "ft_swarm_spawn salt okunur modda kapali (Ayarlar > MCP > Salt okunur mod)."
            : "ft_swarm_spawn izni kapali (Ayarlar > MCP > Arac izinleri > ft_exec).");
    }

    if (cfg.mcpApproval && !AskApproval("ft_swarm_spawn", preset, "Spawn Multi-Agent Swarm Workspace Layout")) {
        return Deny(a, "Kullanici swarm baslatmayi onaylamadi.");
    }

    json::Value ipcReq = json::Value::Object();
    ipcReq["action"] = "swarm";
    ipcReq["preset"] = preset;
    if (args.has("cwd") && args["cwd"].is_string()) {
        ipcReq["cwd"] = args["cwd"].as_string();
    }
    if (args.has("commands") && args["commands"].is_array()) {
        ipcReq["commands"] = args["commands"];
    }

    json::Value ipcResp;
    std::string ipcErr;
    if (!McpBridge::CallGui(ipcReq, ipcResp, ipcErr)) {
        return Fail("Failed to communicate with FullTerminal GUI window: " + ipcErr);
    }

    if (!ipcResp["ok"].as_bool() && ipcResp.has("error") && ipcResp["error"].is_string()) {
        return Fail(ipcResp["error"].as_string());
    }

    std::ostringstream oss;
    oss << "Successfully spawned Swarm Workspace '" << preset << "'.\n";
    if (ipcResp.has("paneCount")) {
        oss << "Panes created: " << ipcResp["paneCount"].as_int() << "\n";
    }
    if (ipcResp.has("tabIndex")) {
        oss << "Tab index: " << ipcResp["tabIndex"].as_int() << "\n";
    }
    return { oss.str(), false };
}

ToolResult HandleFtSessionRecord(const json::Value& args, const Settings& cfg, AuditRec& a) {
    a.action = "ft_session_record";
    a.system = "local";
    std::string act = args.has("action") ? args["action"].as_string() : "status";
    a.detail = "action=" + act;
    if (act != "start" && act != "stop" && act != "status" && act != "toggle") return Fail("Invalid recording action.");
    if (act != "status") {
        if (!ExecAllowed(cfg)) return Deny(a, "Recording changes require write and execution permission.");
        if (cfg.mcpApproval && !AskApproval("ft_session_record", "local", act)) return Deny(a, "Recording request denied.");
    }

    json::Value ipcReq = json::Value::Object();
    ipcReq["action"] = "record";
    ipcReq["sub_action"] = act;
    if (args.has("file_path")) ipcReq["file_path"] = args["file_path"].as_string();

    json::Value ipcResp;
    std::string ipcErr;
    if (!McpBridge::CallGui(ipcReq, ipcResp, ipcErr)) {
        return Fail("Failed to communicate with FullTerminal GUI window: " + ipcErr);
    }
    if (!ipcResp["success"].as_bool(false)) {
        return Fail(ipcResp.has("error") ? ipcResp["error"].as_string() : "Session recording failed.");
    }
    return { ipcResp.dump(), false };
}

// ------------------------------------------------------------- JSON-RPC

json::Value ErrorResponse(const json::Value& id, int code, const std::string& message) {
    json::Value resp = json::Value::Object();
    resp["jsonrpc"] = "2.0";
    resp["id"] = id; // bilinmiyorsa null: JSON-RPC hata yanitinda id zorunlu
    json::Value err = json::Value::Object();
    err["code"] = code;
    err["message"] = message;
    resp["error"] = err;
    return resp;
}

json::Value ToolsCall(const json::Value& params) {
    const Settings cfg = LoadSettings();
    const std::string toolName = params["name"].as_string();
    const json::Value& rawArgs = params["arguments"];
    const json::Value toolArgs = rawArgs.is_object() ? rawArgs : json::Value::Object();

    ToolResult r;
    AuditRec a;
    if (!ServerEnabled(cfg)) {
        a.denied = true;
        r = Fail(kDisabledMsg);
    } else if (toolName == "ft_systems") {
        r = HandleFtSystems(toolArgs, a);
    } else if (toolName == "ft_exec") {
        r = HandleFtExec(toolArgs, cfg, a);
    } else if (toolName == "ft_fs") {
        r = HandleFtFs(toolArgs, cfg, a);
    } else if (toolName == "ft_vault") {
        r = HandleFtVault(toolArgs, cfg, a);
    } else if (toolName == "ft_snippet") {
        r = HandleFtSnippet(toolArgs, cfg, a);
    } else if (toolName == "ft_k8s") {
        r = HandleFtK8s(toolArgs, cfg, a);
    } else if (toolName == "ft_tunnel") {
        r = HandleFtTunnel(toolArgs, cfg, a);
    } else if (toolName == "ft_db") {
        r = HandleFtDb(toolArgs, cfg, a);
    } else if (toolName == "ft_workspace") {
        r = HandleFtWorkspace(toolArgs, cfg, a);
    } else if (toolName == "ft_pane_list") {
        r = HandleFtPaneList(toolArgs, a);
    } else if (toolName == "ft_pane_split") {
        r = HandleFtPaneSplit(toolArgs, cfg, a);
    } else if (toolName == "ft_pane_prompt") {
        r = HandleFtPanePrompt(toolArgs, cfg, a);
    } else if (toolName == "ft_pane_read") {
        r = HandleFtPaneRead(toolArgs, a);
    } else if (toolName == "ft_pane_wait") {
        r = HandleFtPaneWait(toolArgs, a);
    } else if (toolName == "ft_swarm_spawn") {
        r = HandleFtSwarmSpawn(toolArgs, cfg, a);
    } else if (toolName == "ft_session_record") {
        r = HandleFtSessionRecord(toolArgs, cfg, a);
    } else if (toolName == "ft_terminal") {
        if (toolArgs.has("input") || toolArgs.has("command")) {
            r = HandleFtPanePrompt(toolArgs, cfg, a);
        } else {
            r = HandleFtPaneList(toolArgs, a);
        }
    } else {
        r = Fail("Error: Unknown tool '" + toolName + "'.");
    }
    WriteAudit(cfg, toolName.empty() ? "-" : toolName, a);

    json::Value result = json::Value::Object();
    json::Value contentArr = json::Value::Array();
    json::Value textItem = json::Value::Object();
    textItem["type"] = "text";
    textItem["text"] = r.text;
    contentArr.push_back(textItem);
    result["content"] = contentArr;
    result["isError"] = r.isError;
    return result;
}

// Tek bir istegi isler. Yanit gerekmiyorsa (bildirim, istemci yaniti) false doner.
bool HandleRequest(const json::Value& req, json::Value& resp) {
    if (!req.is_object()) {
        resp = ErrorResponse(json::Value(), -32600, "Invalid Request");
        return true;
    }
    const bool hasId = req.has("id");
    const json::Value& id = req["id"];
    if (!req.has("method")) {
        // Istemcinin bize yolladigi yanit (sunucu istek gondermiyor): yok say
        if (req.has("result") || req.has("error")) return false;
        resp = ErrorResponse(hasId ? id : json::Value(), -32600, "Invalid Request");
        return true;
    }
    if (hasId && !(id.is_string() || id.is_number() || id.is_null())) {
        resp = ErrorResponse(json::Value(), -32600, "Invalid Request: bad id");
        return true;
    }
    if (!req["method"].is_string()) {
        if (!hasId) return false;
        resp = ErrorResponse(id, -32600, "Invalid Request: method must be a string");
        return true;
    }
    // id'siz her mesaj bildirimdir (notifications/initialized, notifications/cancelled ...):
    // JSON-RPC 2.0 bildirimlere yanit verilmesini yasaklar.
    if (!hasId) return false;

    const std::string method = req["method"].as_string();
    try {
        json::Value result;
        if (method == "initialize") {
            const Settings cfg = LoadSettings();
            result = json::Value::Object();
            result["protocolVersion"] = g_httpRequest ? "2025-06-18" : "2024-11-05";
            json::Value caps = json::Value::Object();
            caps["tools"] = json::Value::Object();
            caps["prompts"] = json::Value::Object();
            result["capabilities"] = caps;

            json::Value sInfo = json::Value::Object();
            sInfo["name"] = "FullTerminal";
            sInfo["version"] = FT_VERSION;
            result["serverInfo"] = sInfo;
            result["instructions"] = BuildMcpInitializeInstructions(cfg);
        } else if (method == "ping") {
            result = json::Value::Object();
        } else if (method == "tools/list") {
            result = json::Value::Object();
            result["tools"] = BuildToolsList(LoadSettings());
        } else if (method == "prompts/list") {
            const Settings cfg = LoadSettings();
            result = json::Value::Object();
            result["prompts"] = ServerEnabled(cfg) ? BuildMcpPromptsList(cfg) : json::Value::Array();
        } else if (method == "prompts/get") {
            const json::Value& params = req["params"];
            if (!params.is_object() || !params["name"].is_string() ||
                !(params["arguments"].is_null() || params["arguments"].is_object())) {
                resp = ErrorResponse(id, -32602, "Invalid params: expected {name: string, arguments?: object}");
                return true;
            }
            const Settings cfg = LoadSettings();
            if (!ServerEnabled(cfg)) {
                resp = ErrorResponse(id, -32602, kDisabledMsg);
                return true;
            }
            std::string perr;
            if (!GetMcpPrompt(cfg, params["name"].as_string(), params["arguments"], result, perr)) {
                resp = ErrorResponse(id, -32602, perr);
                return true;
            }
        } else if (method == "tools/call") {
            const json::Value& params = req["params"];
            if (!params.is_object() || !params["name"].is_string() ||
                !(params["arguments"].is_null() || params["arguments"].is_object())) {
                resp = ErrorResponse(id, -32602, "Invalid params: expected {name: string, arguments?: object}");
                return true;
            }
            result = ToolsCall(params);
        } else {
            resp = ErrorResponse(id, -32601, "Method not found: " + method);
            return true;
        }
        resp = json::Value::Object();
        resp["jsonrpc"] = "2.0";
        resp["id"] = id;
        resp["result"] = result;
    } catch (const std::exception& e) {
        resp = ErrorResponse(id, -32603, std::string("Internal error: ") + e.what());
    } catch (...) {
        resp = ErrorResponse(id, -32603, "Internal error");
    }
    return true;
}

} // namespace

std::string McpServer::ProcessMessage(const std::string& line, bool http) {
    struct Context { bool old; ~Context() { g_httpRequest = old; } } context{g_httpRequest};
    g_httpRequest = http;
    if (line.empty()) return "";

    bool ok = false;
    const json::Value msg = json::Value::parse(line, &ok);
    if (!ok) {
        // Bozuk/yarim satir asla kismen calistirilmaz
        return ErrorResponse(json::Value(), -32700, "Parse error").dump();
    }

    if (msg.is_array()) {
        if (msg.size() == 0) return ErrorResponse(json::Value(), -32600, "Invalid Request: empty batch").dump();
        json::Value out = json::Value::Array();
        for (const auto& item : msg.arrVal) {
            json::Value r;
            if (HandleRequest(item, r)) out.push_back(r);
        }
        return out.size() == 0 ? "" : out.dump();
    }

    json::Value resp;
    return HandleRequest(msg, resp) ? resp.dump() : "";
}

int McpServer::RunStdio() {
#if defined(_WIN32)
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif

    AgentlessExecutor::SetDataDir(DataDir());
    // Init degil Rescan: basliksiz (ve belki kapali) sunucu ornek YAML yazmasin
    K8sManager::Instance().Rescan(DataDir());

    std::string line;
    while (std::getline(std::cin, line)) {
        // Strip trailing \r if present
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.pop_back();
        }
        // Bazi istemciler (.NET StreamWriter, PowerShell) akisin basina UTF-8 BOM
        // koyar; ilk istek (initialize) parse hatasina dusmesin.
        if (line.size() >= 3 && (unsigned char)line[0] == 0xEF &&
            (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF) {
            line.erase(0, 3);
        }
        if (line.empty()) continue;

        std::string response;
        try {
            response = ProcessMessage(line);
        } catch (...) {
            // Son savunma hatti: tek bir mesaj (orn. bad_alloc) stdio oturumunu bitirmesin
            response = "{\"error\":{\"code\":-32603,\"message\":\"Internal error\"},\"id\":null,\"jsonrpc\":\"2.0\"}";
        }
        if (!response.empty()) {
            std::cout << response << "\n";
            std::cout.flush();
        }
    }

    return 0;
}

} // namespace ft
