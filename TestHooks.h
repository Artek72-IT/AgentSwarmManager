#pragma once
#include <QString>
#include <QUrl>

// Regression-test hook. When ASM_TEST_DEEPSEEK_URL is set to http://127.0.0.1:<port>, DeepSeek chat requests go to a
// local replay server instead of api.deepseek.com, and the DeepSeek balance query is skipped. Any other value is ignored.
inline QUrl testDeepSeekUrl(){
    const QUrl url(QString::fromLocal8Bit(qgetenv("ASM_TEST_DEEPSEEK_URL")).trimmed(),QUrl::StrictMode);
    if(!url.isValid() || url.scheme()!="http" || url.host()!="127.0.0.1" || url.port()<1 || !url.userInfo().isEmpty())
        return {};
    return url;
}

// Same for Claude: when ASM_TEST_CLAUDE_URL is set to http://127.0.0.1:<port>, Claude requests (Anthropic Messages API)
// go to a local replay server instead of api.anthropic.com.
inline QUrl testClaudeUrl(){
    const QUrl url(QString::fromLocal8Bit(qgetenv("ASM_TEST_CLAUDE_URL")).trimmed(),QUrl::StrictMode);
    if(!url.isValid() || url.scheme()!="http" || url.host()!="127.0.0.1" || url.port()<1 || !url.userInfo().isEmpty())
        return {};
    return url;
}

// Same for OpenAI: when ASM_TEST_OPENAI_URL is set to http://127.0.0.1:<port>, OpenAI chat requests go to
// <url>/openai/chat/completions instead of api.openai.com.
inline QUrl testOpenAiUrl(){
    const QUrl url(QString::fromLocal8Bit(qgetenv("ASM_TEST_OPENAI_URL")).trimmed(),QUrl::StrictMode);
    if(!url.isValid() || url.scheme()!="http" || url.host()!="127.0.0.1" || url.port()<1 || !url.userInfo().isEmpty())
        return {};
    return url;
}

// Same for the agents' local model server: when ASM_TEST_LOCAL_PORT names a port, agents on the local provider list
// models and chat at http://127.0.0.1:<port> instead of the port in the agents panel.
inline int testLocalPort(){
    bool ok=false;
    const int port=qEnvironmentVariable("ASM_TEST_LOCAL_PORT").trimmed().toInt(&ok);
    return ok && port>0 && port<65536?port:0;
}

// Same for AgentWiki's web research: when ASM_TEST_SEARCH_URL is set to http://127.0.0.1:<port>, searches go to that
// server instead of the search service, and fetch_url may download pages from that address and port only (every other
// local address stays refused).
inline QUrl testSearchUrl(){
    const QUrl url(QString::fromLocal8Bit(qgetenv("ASM_TEST_SEARCH_URL")).trimmed(),QUrl::StrictMode);
    if(!url.isValid() || url.scheme()!="http" || url.host()!="127.0.0.1" || url.port()<1 || !url.userInfo().isEmpty())
        return {};
    return url;
}

// Same for the local decision model used by estimate: when ASM_TEST_DECISION_PORT names a port, the Manager asks
// http://127.0.0.1:<port>/v1/systemone instead of the port in the user's Decision Models settings.
inline int testDecisionPort(){
    bool ok=false;
    const int port=qEnvironmentVariable("ASM_TEST_DECISION_PORT").trimmed().toInt(&ok);
    return ok && port>0 && port<65536?port:0;
}

// Same for the automatic start of the local model server: when ASM_TEST_LOCAL_MODEL names a file, the Manager uses it as
// the local model, and starts its server when a project opens also without a window (--api-only).
inline QString testLocalModel(){return qEnvironmentVariable("ASM_TEST_LOCAL_MODEL").trimmed();}

// Regression-test hook for interrupted tasks. When ASM_TEST_CRASH_AT names one of the points below and the replay
// server above is set, the Manager ends at once the first time it reaches that point, as on a power loss: no clean
// shutdown, no state saved after that moment. The replay suite then starts the Manager again and resumes the task.
//   publish.tool_saved   publishTool saved the tool file, not yet its guide nor the published_tools row
//   build.published      a C++ build compiled and published its executable, before the Manager reports it
//   tool.started         a tool process started, before it finishes
//   file.written         write_file saved and recorded a file, before the next checkpoint
//   file.saved           write_file saved a file, before recording the call's effect
//   patch.saved          apply_patch changed a file, before recording that the patch is done
//   tool.outputs_saved   a tool finished and its files were saved in TaskFiles, before the Manager reports it
void testCrashPoint(const char *point);
