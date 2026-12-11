#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QStringList>
#include <QUrl>

// The chat request for one agent turn, shaped for its provider: endpoint, headers and body fields (streaming,
// reasoning effort, tool choice, local sampling, prompt cache key). It reads no settings and sends nothing, so the
// provider rules can be checked on their own (tests/provider/ProviderRequestTest.cpp).
struct ProviderRequestSpec{
    QString service;                // provider id as stored in the profile, e.g. "DeepSeek"
    QString model;
    QString actor;                  // agent whose turn this is (tool choice depends on it)
    QString runActor;               // agent the request is billed to and shown as
    bool local=false, openai=false, deepseek=false, plus=false;
    bool coder=false;               // the turn may revise a source: longer transfer timeout
    int localPort=0;
    QJsonArray messages, tools;
    int maxOutput=0;
    QString profileEffort;          // reasoning effort chosen in the agent profile
    QJsonObject localSampling;      // local server only: body fields set in Local AI settings (temperature, top_k...)
    QString localEffort="default";  // local server only: reasoning effort from Local AI settings
    bool cacheAffinity=false;       // OpenAI and ChatGPT: send a prompt cache key
    QString cacheSeed;              // stable per project, part of the cache key
    QByteArray key;                 // bearer key, empty for the local server
    QUrl replayServer;              // regression tests: DeepSeek requests go to this server
    QStringList operations;         // regression tests: "operation=alias" for the replay server
    QJsonObject (*toResponses)(QJsonObject)=nullptr; // ChatGPT: converts a chat body to the Responses API
};

struct ProviderRequest{
    QNetworkRequest request;
    QJsonObject body;
    bool stream=false;              // the reply is read as server-sent events
    QString effort;                 // reasoning effort actually sent, empty when none
    int transferTimeoutMs=0;
    bool cacheKey=false;
    bool replay=false;              // sent to the regression replay server
};

ProviderRequest buildProviderRequest(const ProviderRequestSpec &spec);
