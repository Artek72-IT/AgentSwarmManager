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
