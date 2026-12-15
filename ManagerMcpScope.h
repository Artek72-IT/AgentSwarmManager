#pragma once
#include <QtGlobal>
#include <QString>

inline constexpr auto managerMcpProject="12-TestDeepSeekFlash";
inline constexpr auto managerMcpProjectsFolder="McpExperiments";
inline constexpr auto managerMcpProjectNamePattern="[A-Za-z0-9][A-Za-z0-9_-]{0,79}";
inline constexpr auto managerMcpCreatePath="/api/v1/mcp/projects";
inline constexpr auto managerMcpTokenVariable="ASM_MANAGER_MCP_TOKEN";
inline constexpr auto managerMcpTokenContext="AgentSwarmManager/MCP/12-TestDeepSeekFlash/v1";
inline constexpr int managerMcpPort=9090;

// The port MCP requests use: 9090, or for regression tests ASM_TEST_MCP_PORT (1024-65535), honored only while
// ASM_TEST_DEEPSEEK_URL is also set (TestHooks.h), so a test Manager can run beside the user's own Manager.
inline int managerMcpListenPort(){
    if(qEnvironmentVariableIsEmpty("ASM_TEST_DEEPSEEK_URL"))return managerMcpPort;
    bool ok=false;
    const int port=qEnvironmentVariableIntValue("ASM_TEST_MCP_PORT",&ok);
    return ok && port>=1024 && port<=65535?port:managerMcpPort;
}
