#include "mcp/McpServer.h"
#include "mcp/McpPrompt.h"
#include "mcp/Json.h"
#include "core/I18n.h"
#include "core/Settings.h"
#include "core/Utf8.h"
#include "ui/MainWindow.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace ft { const wchar_t* MainWindow::ClassName() { return L"FullTerminalTestWindow"; } }

int main() {
    using namespace ft;
    const std::wstring dataDir = PortableDataDir();

    // Helper to invoke tools/call via McpServer::ProcessMessage
    auto parse = [](const std::string& request) {
        bool ok = false;
        auto result = json::Value::parse(McpServer::ProcessMessage(request), &ok);
        assert(ok);
        return result;
    };
    auto callTool = [&](const std::string& name, const json::Value& args, int id = 10) {
        json::Value req = json::Value::Object();
        req["jsonrpc"] = "2.0";
        req["id"] = id;
        req["method"] = "tools/call";
        req["params"]["name"] = name;
        req["params"]["arguments"] = args;
        return parse(req.dump());
    };
    auto toolText = [](const json::Value& resp) -> std::string {
        return resp["result"]["content"][0]["text"].as_string();
    };
    auto isToolErr = [](const json::Value& resp) -> bool {
        return resp["result"]["isError"].as_bool();
    };

    // 1. Token DPAPI/OS secret storage & clearing
    Settings cfg;
    cfg.mcpEnabled = true;
    cfg.mcpStdio = true;
    cfg.mcpReadOnly = false;
    cfg.mcpAllowRun = cfg.mcpAllowFiles = true;
    cfg.mcpApproval = false;
    cfg.mcpAudit = false;
    cfg.mcpToken = L"test-token-for-dpapi-storage-123456789";
    cfg.Save(dataDir);

    Settings restored;
    restored.Load(dataDir);
    assert(restored.mcpToken == cfg.mcpToken);
    std::ifstream in(std::filesystem::path(dataDir) / "settings.ini");
    std::string text((std::istreambuf_iterator<char>(in)), {});
    in.close();
    assert(text.find("test-token-for-dpapi") == std::string::npos);

    restored.mcpToken.clear();
    restored.Save(dataDir);
    Settings cleared;
    cleared.Load(dataDir);
    assert(cleared.mcpToken.empty());

    // Re-enable full permissions for tool tests
    cfg.mcpHttp = true;
    cfg.mcpToken = L"secret-http-bearer-token-value-1234567890";
    cfg.language = L"en";
    cfg.Save(dataDir);

    // 2. initialize + instructions + prompts/list + prompts/get
    auto initEn = parse(R"({"jsonrpc":"2.0","id":1,"method":"initialize"})");
    assert(initEn["result"]["serverInfo"]["name"].as_string() == "FullTerminal");
    assert(initEn["result"]["capabilities"].has("prompts"));
    const std::string instrEn = initEn["result"]["instructions"].as_string();
    assert(!instrEn.empty());

    cfg.language = L"tr";
    cfg.Save(dataDir);
    auto initTr = parse(R"({"jsonrpc":"2.0","id":1,"method":"initialize"})");
    const std::string instrTr = initTr["result"]["instructions"].as_string();
    assert(!instrTr.empty() && instrTr != instrEn);

    auto plist = parse(R"({"jsonrpc":"2.0","id":2,"method":"prompts/list"})");
    assert(plist["result"]["prompts"].size() == 4);
    for (const auto* pname : {"ft_connect_guide", "ft_setup_server", "ft_setup_k8s", "ft_setup_database"}) {
        json::Value preq = json::Value::Object();
        preq["jsonrpc"] = "2.0";
        preq["id"] = 20;
        preq["method"] = "prompts/get";
        preq["params"]["name"] = pname;
        preq["params"]["arguments"] = json::Value::Object();
        auto pres = parse(preq.dump());
        assert(pres.has("result") && !pres.has("error"));
        const std::string ptxt = pres["result"]["messages"][0]["content"]["text"].as_string();
        assert(!ptxt.empty());
        assert(ptxt.find("secret-http-bearer-token-value") == std::string::npos);
    }

    // 3. 16-language AI Connection Prompt validation (every single language must be localized & distinct from EN)
    {
        const std::wstring enPrompt = BuildAiConnectPrompt(cfg, L"C:\\Tools\\FullTerminal.exe", LangId::En, false);
        assert(!enPrompt.empty());
        assert(enPrompt.find(L"<YOUR_MCP_TOKEN>") != std::wstring::npos);
        assert(enPrompt.find(L"secret-http-bearer-token-value") == std::wstring::npos);

        const std::wstring enPromptSec = BuildAiConnectPrompt(cfg, L"C:\\Tools\\FullTerminal.exe", LangId::En, true);
        assert(enPromptSec.find(L"secret-http-bearer-token-value") != std::wstring::npos);

        for (const auto& langInfo : I18n::Languages()) {
            const McpPromptUiStrings ui = GetMcpPromptUiStrings(langInfo.id);
            assert(ui.sectionCaption && ui.sectionCaption[0] != L'\0');
            assert(ui.description && ui.description[0] != L'\0');
            assert(ui.copyButton && ui.copyButton[0] != L'\0');
            assert(ui.copiedToast && ui.copiedToast[0] != L'\0');
            assert(ui.hubCopyButton && ui.hubCopyButton[0] != L'\0');

            const std::wstring prompt = BuildAiConnectPrompt(cfg, L"C:\\Tools\\FullTerminal.exe", langInfo.id, false);
            assert(!prompt.empty());
            assert(prompt.find(L"ft_vault") != std::wstring::npos);
            assert(prompt.find(L"secret-http-bearer-token-value") == std::wstring::npos);
            if (langInfo.id != LangId::En) {
                assert(prompt != enPrompt);
            }
        }
    }

    // 4. tools/list has all 16 tools when writable & enabled
    auto list = parse(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})");
    assert(list["result"]["tools"].size() == 16);
    {
        std::set<std::string> names;
        for (const auto& t : list["result"]["tools"].arrVal) names.insert(t["name"].as_string());
        for (const auto* exp : {
                 "ft_systems", "ft_exec", "ft_fs", "ft_vault", "ft_snippet", "ft_k8s", "ft_tunnel",
                 "ft_db", "ft_workspace", "ft_pane_list", "ft_pane_split", "ft_pane_prompt",
                 "ft_pane_read", "ft_pane_wait", "ft_swarm_spawn", "ft_session_record"
             }) {
            assert(names.count(exp) == 1);
        }
    }

    // Notifications & Parse error
    assert(McpServer::ProcessMessage(R"({"jsonrpc":"2.0","method":"notifications/initialized"})").empty());
    assert(parse("{")["error"]["code"].as_int() == -32700);

    // 5. ft_vault rich host & identity CRUD + secret isolation + validation
    std::string addedHostId, addedIdentityId;
    {
        json::Value a = json::Value::Object();
        a["action"] = "add_identity";
        a["name"] = "prod-deployer";
        a["username"] = "deploy";
        a["auth"] = "password";
        a["password"] = "SUPER_SECRET_ID_PASS_991";
        auto r = callTool("ft_vault", a);
        assert(!isToolErr(r));
        const std::string t = toolText(r);
        const size_t pos = t.find("ID: ");
        assert(pos != std::string::npos);
        addedIdentityId = t.substr(pos + 4);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "add_host";
        a["label"] = "api-prod-01";
        a["address"] = "10.20.30.40";
        a["port"] = 2222;
        a["username"] = "ubuntu";
        a["auth"] = "password";
        a["password"] = "SUPER_SECRET_HOST_PASS_882";
        a["identity_id"] = addedIdentityId;
        a["group"] = "Production";
        a["tags"] = "api,eu-west";
        a["jump_host"] = "bastion@10.0.0.1";
        a["notes"] = "Primary API server";
        a["production"] = true;
        auto r = callTool("ft_vault", a);
        assert(!isToolErr(r));
        const std::string t = toolText(r);
        const size_t pos = t.find("ID: ");
        assert(pos != std::string::npos);
        addedHostId = t.substr(pos + 4);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "list";
        a["group"] = "Production";
        auto r = callTool("ft_vault", a);
        assert(!isToolErr(r));
        const std::string t = toolText(r);
        assert(t.find("api-prod-01") != std::string::npos);
        assert(t.find("10.20.30.40:2222") != std::string::npos);
        assert(t.find("SUPER_SECRET_HOST_PASS_882") == std::string::npos);
        assert(t.find("SUPER_SECRET_ID_PASS_991") == std::string::npos);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "get_host";
        a["id"] = addedHostId;
        auto r = callTool("ft_vault", a);
        assert(!isToolErr(r));
        const std::string t = toolText(r);
        assert(t.find("Jump Host: bastion@10.0.0.1") != std::string::npos);
        assert(t.find("Production: yes") != std::string::npos);
        assert(t.find("SUPER_SECRET_HOST_PASS_882") == std::string::npos);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "update_host";
        a["id"] = addedHostId;
        a["port"] = 2200;
        a["tags"] = "api,updated";
        auto r = callTool("ft_vault", a);
        assert(!isToolErr(r));
    }
    {
        // Reject invalid jump_host injection
        json::Value a = json::Value::Object();
        a["action"] = "add_host";
        a["address"] = "10.0.0.5";
        a["jump_host"] = "-oProxyCommand=calc";
        auto r = callTool("ft_vault", a);
        assert(isToolErr(r));
    }

    // 6. ft_snippet CRUD & export_yaml
    std::string cmdSnippetId, yamlSnippetId;
    {
        json::Value a = json::Value::Object();
        a["action"] = "add";
        a["title"] = "Docker Disk Cleanup";
        a["command"] = "docker system df";
        a["category"] = "Docker";
        a["description"] = "Inspect docker disk usage";
        auto r = callTool("ft_snippet", a);
        assert(!isToolErr(r));
        const std::string t = toolText(r);
        const size_t pos = t.find("ID: ");
        assert(pos != std::string::npos);
        cmdSnippetId = t.substr(pos + 4);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "add";
        a["title"] = "MCP Test Redis Pod";
        a["category"] = "K8s";
        a["is_yaml"] = true;
        a["yaml_content"] = "apiVersion: v1\nkind: Pod\nmetadata:\n  name: mcp-redis\n  namespace: cache\nspec:\n  containers:\n  - name: redis\n    image: redis:7-alpine\n";
        auto r = callTool("ft_snippet", a);
        assert(!isToolErr(r));
        const std::string t = toolText(r);
        const size_t pos = t.find("ID: ");
        assert(pos != std::string::npos);
        yamlSnippetId = t.substr(pos + 4);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "get";
        a["id"] = cmdSnippetId;
        auto r = callTool("ft_snippet", a);
        assert(!isToolErr(r) && toolText(r).find("docker system df") != std::string::npos);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "update";
        a["id"] = cmdSnippetId;
        a["command"] = "docker system df -v";
        auto r = callTool("ft_snippet", a);
        assert(!isToolErr(r));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "export_yaml";
        a["id"] = yamlSnippetId;
        auto r = callTool("ft_snippet", a);
        assert(!isToolErr(r));
        assert(std::filesystem::exists(std::filesystem::path(dataDir) / "k8s" / "MCP_Test_Redis_Pod.yaml"));
    }
    {
        // Built-in removal rejected
        json::Value a = json::Value::Object();
        a["action"] = "remove";
        a["id"] = "sys_1";
        assert(isToolErr(callTool("ft_snippet", a)));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "remove";
        a["id"] = cmdSnippetId;
        assert(!isToolErr(callTool("ft_snippet", a)));
        a["id"] = yamlSnippetId;
        assert(!isToolErr(callTool("ft_snippet", a)));
    }

    // 7. ft_k8s add_yaml, kubeconfig secret redaction, context switch, path traversal guard
    {
        json::Value a = json::Value::Object();
        a["action"] = "add_yaml";
        a["filename"] = "../escape.yaml";
        a["content"] = "apiVersion: v1\nkind: Pod\nmetadata:\n  name: bad\n";
        assert(isToolErr(callTool("ft_k8s", a)));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "add_yaml";
        a["filename"] = "not-k8s.yaml";
        a["content"] = "hello: world\n";
        assert(isToolErr(callTool("ft_k8s", a)));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "add_yaml";
        a["filename"] = "mcp-demo-deploy.yaml";
        a["overwrite"] = true;
        a["content"] = "apiVersion: apps/v1\nkind: Deployment\nmetadata:\n  name: mcp-web\n  namespace: prod\nspec:\n  template:\n    spec:\n      containers:\n      - name: web\n        image: nginx:1.27\n";
        auto r = callTool("ft_k8s", a);
        assert(!isToolErr(r));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "get_yaml";
        a["filename"] = "mcp-demo-deploy.yaml";
        auto r = callTool("ft_k8s", a);
        assert(!isToolErr(r) && toolText(r).find("nginx:1.27") != std::string::npos);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "add_yaml";
        a["filename"] = "mcp-test-kubeconfig.yaml";
        a["overwrite"] = true;
        a["content"] =
            "apiVersion: v1\nkind: Config\ncurrent-context: dev-ctx\n"
            "clusters:\n- name: dev-cluster\n  cluster:\n    server: https://127.0.0.1:6443\n"
            "contexts:\n- name: dev-ctx\n  context:\n    cluster: dev-cluster\n    namespace: default\n"
            "- name: prod-ctx\n  context:\n    cluster: dev-cluster\n    namespace: prod\n"
            "users:\n- name: admin\n  user:\n    token: KUBECONFIG_SECRET_TOKEN_XYZ777\n";
        auto r = callTool("ft_k8s", a);
        assert(!isToolErr(r));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "get_yaml";
        a["filename"] = "mcp-test-kubeconfig.yaml";
        auto r = callTool("ft_k8s", a);
        assert(!isToolErr(r));
        const std::string t = toolText(r);
        assert(t.find("Redacted") != std::string::npos);
        assert(t.find("KUBECONFIG_SECRET_TOKEN_XYZ777") == std::string::npos);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "set_active_context";
        a["filename"] = "mcp-test-kubeconfig.yaml";
        a["context"] = "prod-ctx";
        auto r = callTool("ft_k8s", a);
        assert(!isToolErr(r) && toolText(r).find("prod-ctx") != std::string::npos);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "remove_yaml";
        a["filename"] = "mcp-demo-deploy.yaml";
        assert(!isToolErr(callTool("ft_k8s", a)));
        a["filename"] = "mcp-test-kubeconfig.yaml";
        assert(!isToolErr(callTool("ft_k8s", a)));
        a["filename"] = "MCP_Test_Redis_Pod.yaml";
        assert(!isToolErr(callTool("ft_k8s", a)));
    }

    // 8. ft_tunnel CRUD & validation
    std::string tunnelId;
    {
        json::Value a = json::Value::Object();
        a["action"] = "add";
        a["name"] = "pg-tunnel";
        a["host"] = addedHostId;
        a["type"] = "local";
        a["local_port"] = 15432;
        a["remote_host"] = "127.0.0.1";
        a["remote_port"] = 5432;
        auto r = callTool("ft_tunnel", a);
        assert(!isToolErr(r));
        const std::string t = toolText(r);
        const size_t pos = t.find("ID: ");
        assert(pos != std::string::npos);
        tunnelId = t.substr(pos + 4);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "list";
        auto r = callTool("ft_tunnel", a);
        assert(!isToolErr(r) && toolText(r).find("pg-tunnel") != std::string::npos);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "add";
        a["name"] = "bad-tunnel";
        a["host"] = addedHostId;
        a["remote_host"] = "-oProxyCommand=bad";
        assert(isToolErr(callTool("ft_tunnel", a)));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "remove";
        a["id"] = tunnelId;
        assert(!isToolErr(callTool("ft_tunnel", a)));
    }

    // Clean up test vault host & identity
    {
        json::Value a = json::Value::Object();
        a["action"] = "remove_host";
        a["id"] = addedHostId;
        assert(!isToolErr(callTool("ft_vault", a)));
        a["action"] = "remove_identity";
        a["id"] = addedIdentityId;
        assert(!isToolErr(callTool("ft_vault", a)));
    }

    // 9. ft_db full SQLite workflow (profile CRUD, catalog, describe, query, read-only check)
    const std::filesystem::path sqliteFile = std::filesystem::path(dataDir) / "mcp_test_db.sqlite";
    std::error_code ec;
    std::filesystem::remove(sqliteFile, ec);
    std::string dbProfId;
    {
        json::Value a = json::Value::Object();
        a["action"] = "add_profile";
        a["name"] = "mcp-sqlite-test";
        a["engine"] = "sqlite";
        a["database"] = WideToUtf8(sqliteFile.wstring());
        a["password"] = "DB_SECRET_NEVER_PRINT";
        auto r = callTool("ft_db", a);
        assert(!isToolErr(r));
        const std::string t = toolText(r);
        const size_t pos = t.find("ID: ");
        assert(pos != std::string::npos);
        dbProfId = t.substr(pos + 4);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "list_profiles";
        auto r = callTool("ft_db", a);
        assert(!isToolErr(r));
        assert(toolText(r).find("mcp-sqlite-test") != std::string::npos);
        assert(toolText(r).find("DB_SECRET_NEVER_PRINT") == std::string::npos);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "test_connection";
        a["id"] = dbProfId;
        assert(!isToolErr(callTool("ft_db", a)));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "query";
        a["id"] = dbProfId;
        a["sql"] = "CREATE TABLE items (id INTEGER PRIMARY KEY, title TEXT NOT NULL); INSERT INTO items (id, title) VALUES (1, 'alpha');";
        assert(!isToolErr(callTool("ft_db", a)));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "query";
        a["id"] = dbProfId;
        a["sql"] = "SELECT id, title FROM items;";
        auto r = callTool("ft_db", a);
        assert(!isToolErr(r) && toolText(r).find("alpha") != std::string::npos);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "list_tables";
        a["id"] = dbProfId;
        auto r = callTool("ft_db", a);
        assert(!isToolErr(r) && toolText(r).find("items") != std::string::npos);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "describe_table";
        a["id"] = dbProfId;
        a["table"] = "items";
        auto r = callTool("ft_db", a);
        assert(!isToolErr(r) && toolText(r).find("title") != std::string::npos);
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "update_profile";
        a["id"] = dbProfId;
        a["read_only"] = true;
        assert(!isToolErr(callTool("ft_db", a)));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "query";
        a["id"] = dbProfId;
        a["sql"] = "INSERT INTO items (id, title) VALUES (2, 'blocked');";
        assert(isToolErr(callTool("ft_db", a)));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "remove_profile";
        a["id"] = dbProfId;
        assert(!isToolErr(callTool("ft_db", a)));
    }
    std::filesystem::remove(sqliteFile, ec);

    // 10. Read-only mode gates across all write tools
    cfg.mcpReadOnly = true;
    cfg.Save(dataDir);
    for (const auto* name : {"ft_exec", "ft_pane_prompt", "ft_pane_split", "ft_swarm_spawn", "ft_session_record"}) {
        auto req = json::Value::Object();
        req["jsonrpc"] = "2.0";
        req["id"] = 3;
        req["method"] = "tools/call";
        req["params"]["name"] = name;
        req["params"]["arguments"]["action"] = "start";
        assert(isToolErr(parse(req.dump())));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "add_host"; a["address"] = "1.2.3.4";
        assert(isToolErr(callTool("ft_vault", a)));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "add"; a["title"] = "x"; a["command"] = "echo x";
        assert(isToolErr(callTool("ft_snippet", a)));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "add_yaml"; a["filename"] = "a.yaml"; a["content"] = "kind: Pod\nmetadata:\n  name: p\n";
        assert(isToolErr(callTool("ft_k8s", a)));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "add"; a["name"] = "t"; a["host"] = "h";
        assert(isToolErr(callTool("ft_tunnel", a)));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "add_profile"; a["name"] = "p"; a["engine"] = "sqlite";
        assert(isToolErr(callTool("ft_db", a)));
    }
    {
        json::Value a = json::Value::Object();
        a["action"] = "navigate"; a["view"] = "hosts";
        assert(isToolErr(callTool("ft_workspace", a)));
    }
    // Read-only list actions still succeed
    {
        json::Value a = json::Value::Object();
        a["action"] = "list";
        assert(!isToolErr(callTool("ft_vault", a)));
        assert(!isToolErr(callTool("ft_snippet", a)));
        assert(!isToolErr(callTool("ft_k8s", a)));
        assert(!isToolErr(callTool("ft_tunnel", a)));
        json::Value dbList = json::Value::Object();
        dbList["action"] = "list_profiles";
        assert(!isToolErr(callTool("ft_db", dbList)));
    }

    // 11. Disabled server hides all tools
    cfg.mcpEnabled = false;
    cfg.Save(dataDir);
    assert(parse(R"({"jsonrpc":"2.0","id":4,"method":"tools/list"})")["result"]["tools"].size() == 0);

    std::cout << "PASS: 16 MCP tools, 16-language prompts, Vault/Snippet/K8s/Tunnel/DB workflows, redaction, read-only gates, and DPAPI storage\n";
}
