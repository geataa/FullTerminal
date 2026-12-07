#pragma once

#include "core/I18n.h"
#include "core/Settings.h"
#include "mcp/Json.h"
#include <string>

namespace ft {

struct McpPromptUiStrings {
    const wchar_t* sectionCaption;
    const wchar_t* description;
    const wchar_t* copyButton;
    const wchar_t* copiedToast;
    const wchar_t* hubCopyButton;
};

LangId LangIdFromCode(const std::wstring& code);
const wchar_t* LangNativeName(LangId lang);
McpPromptUiStrings GetMcpPromptUiStrings(LangId lang);

// Generates a complete AI onboarding & connection prompt in the requested language (all 16 LangId values).
// includeSecrets=false MUST replace cfg.mcpToken with "<YOUR_MCP_TOKEN>" (for GUI preview & MCP prompts/get).
// includeSecrets=true embeds cfg.mcpToken in the HTTP Authorization header when HTTP is enabled and token is set.
std::wstring BuildAiConnectPrompt(const Settings& cfg, const std::wstring& exePath,
                                  LangId lang, bool includeSecrets = false);

// Concise localized UTF-8 instructions returned in MCP initialize.result.instructions using cfg.language.
std::string BuildMcpInitializeInstructions(const Settings& cfg);

// JSON array of MCP prompt definitions for prompts/list (localized to cfg.language).
json::Value BuildMcpPromptsList(const Settings& cfg);

// Resolves prompts/get for ft_connect_guide, ft_setup_server, ft_setup_k8s, ft_setup_database.
// Optional arguments["language"] overrides cfg.language. Always keeps includeSecrets=false.
bool GetMcpPrompt(const Settings& cfg, const std::string& name, const json::Value& arguments,
                  json::Value& outResult, std::string& outErr);

} // namespace ft
