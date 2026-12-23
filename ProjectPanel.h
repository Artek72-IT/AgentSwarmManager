#pragma once
#include <QPointer>
#include <QProcess>
#include <QtWidgets>
#include <QtNetwork>
#include <QtSql>
#include <functional>
#include <limits>
#include "DecisionProfiles.h"

// The visible coordinator owns the project. Each active task uses a hidden instance with its own snapshot and pending operations.
class LocalChatStream;
class ProjectPanel : public QWidget {
public:
    // The local model server, shown in the Manager window with a Start/Stop button. localModelDetail is the model's name or
    // the reason why it is not available.
    enum class LocalModel{Unused,Checking,Loading,Ready,Stopped,Failed};
    LocalModel localModelState=LocalModel::Unused;
    QString localModelDetail;
    bool autoStartLocalModel=false;  // set by the Manager window; the modes without a window never start it
    std::function<void()> localModelChanged;
    bool startLocalServer();
    void stopLocalServer();
    bool localServerRunning() const;
    bool localModelPending() const;
    QString localModelText() const;
    explicit ProjectPanel(std::function<void(QString)> audit, std::function<bool(QString)> openLog = {}, std::function<bool()> clearLog = {});
    bool canClose();
    bool openFolder(const QString &folder,bool saveCurrent=true,QString *error=nullptr);
    std::function<void(QString,QString,QString,QString)> showLocalOutput;
    std::function<void(QString,QString,QString)> showActivity;
    std::function<void(const QString &,bool)> updateTaskTimer;
    std::function<void(QString,QString,QString,QString)> showSentMarkdown;
private:
    friend class ManagerApi;
    bool apiProjectReady=false;
    void releaseProject();
    QJsonObject apiOcrRun;
    bool apiTaskStatus(const QString &id,QJsonObject &result,bool anyTask=false);
    bool saveMasterAssignment(const QString &task,QString &error);
    bool apiTaskProgress(const QString &id,const QString &state,QJsonObject &progress);
    bool saveApiTaskMarkdown(const QString &id,const QString &name,const QString &text);
    bool saveApiTaskFile(const QString &id,const QString &name,const QByteArray &bytes);
    bool recordApiExperiment(const QString &id,const QJsonObject &data,int tokenBudget);
    void captureApiOutput(const QString &name,const QString &requested);
    bool apiArtifacts(const QString &id,QJsonArray &artifacts);
    bool saveApiExecution(const QString &id,const QJsonArray &artifacts);
    void saveApiTaskResult(const QString &id);
    std::function<void(QString)> log;
    std::function<bool(QString)> openProjectLog;
    std::function<bool()> resetProjectLog;
    QSqlDatabase db;
    QNetworkAccessManager net, loopback;
    QCheckBox *localOnly = nullptr;
    QCheckBox *web = nullptr;
    QSpinBox *port = nullptr;
    QLineEdit *resource = nullptr;
    QCheckBox *agentWeb = nullptr;
    QLineEdit *allowedSite = nullptr;
    void fetchPage(QUrl url, QString actor, QString payload, QString previous);
    QString attachment;
    QComboBox *agent = nullptr, *provider = nullptr;
    QString selectedProvider() const{return provider->currentData().toString();}
    void selectProvider(const QString &id){provider->setCurrentIndex(provider->findData(id));}
    static QString displayProvider(const QString &id);
    static QString displayTaskState(const QString &state);
    QComboBox *model = nullptr, *effort = nullptr;
    QComboBox *cloudTurnMemory = nullptr;
    static int defaultCloudOutputTokens(const QString &role,const QString &provider){
        if(provider=="DeepSeek" || provider=="Claude")return 32768;  // reasoning counts toward the limit
        return role.startsWith("AgentCoder")?4096:2048;
    }
    // The largest output a provider accepts: DeepSeek refuses max_tokens above 393,216 with HTTP 400.
    static int cloudOutputCeiling(const QString &provider){
        return provider=="DeepSeek"?393216:std::numeric_limits<int>::max();
    }
    QSpinBox *cloudOutputTokens = nullptr;
    // Input prepared for each cloud request, in tokens (about two bytes of prompt each).
    static constexpr int defaultCloudContextTokens=16384;
    // When an agent is switched to a cloud provider its limits rise at least to these, never lower: an agent moved from
    // Locale keeps otherwise the small values shown for a local model, and with DeepSeek or Claude the reasoning counts
    // toward the output limit, so a 2048 limit cuts the answers off. The limits are caps, not spending: a request pays
    // for the tokens it uses, while the context is sent with each request, so it is raised less.
    static constexpr int cloudSwitchOutputTokens=32768;
    static constexpr int cloudSwitchContextTokens=65536;
    static bool cloudProvider(const QString &provider){
        return provider=="OpenAI" || provider=="DeepSeek" || provider=="Claude" || provider=="ChatGPT Plus";
    }
    QSpinBox *cloudContextTokens = nullptr;
    QCheckBox *promptCacheAffinity = nullptr;
    QJsonObject catalog, levels;
    bool readCatalog();
    void fillModels(QString selected={});
    void fillLevels(QString selected={});
    QPlainTextEdit *md = nullptr, *output = nullptr;
    QLabel *summary = nullptr;
    QLabel *tokenStatus = nullptr;
    QTimer tokenStatusTimer;
    QString tokenUsageText;
    QMap<QString,QString> providerTokenStatus;
    quint64 tokenStatusGeneration=0;
    void scheduleTokenStatus();
    void updateTokenStatus();
    void renderTokenStatus();
    void pollProviderStatus(bool deepSeek,bool openai);
    QLabel *taskOutcome = nullptr;
    QWidget *editor = nullptr;
    QPushButton *open = nullptr;
    QSpinBox *budget = nullptr;
    QSpinBox *reviewThreshold = nullptr;
    QSpinBox *aliasLength= nullptr;
    QCheckBox *useCondenser= nullptr;
    QCheckBox *useFlow= nullptr;
    QCheckBox *useFlowApproval= nullptr;
    QString lastSqlError;   // text of the latest failed statement, for errors shown in the dashboard
    QSpinBox *condenserTriggerTokens= nullptr;
    QSpinBox *condenserSummaryTokens= nullptr;
    QCheckBox *reviewHtml= nullptr;
    QCheckBox *enableInspector=nullptr, *enableCoder=nullptr;
    QCheckBox *pauseManagerRequests= nullptr;
    QCheckBox *useMarkdownMemory= nullptr;
    QSpinBox *reviewLimit= nullptr, *masterLimit= nullptr;
    QString current;
    bool busy = false;
    bool sql(QString statement, QVariantList values = {}, QSqlQuery *result = nullptr);
    bool save();
    bool initializeAgent(const QString &id);
    bool privateText(QString id, QString &text, bool write);
    void credentialsDialog();
    // Recurring tasks (RecurringTasks.cpp): schedules that queue an AgentMaster task every N minutes.
    void recurringTasksDialog();
    void runDueRecurringTasks();
    bool startRecurringTask(const QString &id,bool manual,QString &error,QString *taskId=nullptr);
    // {{file TaskFiles/...}} in an assignment replaced by the files as they are now (Recurring::includeFiles).
    QString expandFilePlaceholders(const QString &assignment,QString &out);
    QJsonArray recurringTaskList();
    bool saveRecurringTask(const QJsonObject &input,QJsonObject &saved,QString &error);
    bool deleteRecurringTask(const QString &id);
    QTimer recurringTimer;
    // Project reset (ProjectReset.cpp): the work done goes, after a backup in ResetBackups/<time>; the structure stays.
    QString projectResetBlocker();
    bool projectResetPlan(bool wiki,QJsonObject &plan,QString &error);
    bool resetProject(bool wiki,QJsonObject &report,QString &error);
    void resetProjectDialog();
    void refreshToolIndex();
    void plusLogin();
    void plusRefresh(QString actor, QString payload);
    bool plusRefreshing=false;
    static QJsonObject plusBody(QJsonObject body);
    static QJsonObject plusResponse(QByteArray bytes);
    bool credentials(QString service,QJsonObject &record,bool write=false);
    bool setProjectDeepSeekKey(const QString &key);
    void localSettings();
    // Queries of the local model server (LocalServer.cpp); its state is in the public part, for the Manager window.
    enum class LocalProbe{Nobody,Loading,Ready,Other};
    // In place of a drafter's file name: llama.cpp drafts from the text already in the context, without a second model.
    static constexpr const char *ngramDrafter="ngram-mod";
    QProcess *localServer=nullptr;
    QTimer localModelTimer;
    QElapsedTimer localServerClock;
    int localModelGeneration=0;
    void openLocalModel();
    void followLocalModel();
    void pollLocalModel();
    QStringList localAgents();
    QString localModelPath() const;
    void setLocalModel(LocalModel state,const QString &detail={});
    void probeLocalModel(std::function<void(LocalProbe,const QString &)> found);
    void showLocalProbe(LocalProbe probe,const QString &name);
    qsizetype localPromptBytes=0;  // the size of the request being answered
    void measureLocalPrompt(const QString &actor,int http,qint64 promptTokens);
    void showDecisionModels();
    QJsonObject decisionConfiguration() const;
    bool consultWikiMatches(const QString &query,const QJsonObject &page,const QString &continuation);
    bool routeMasterDecision(const QString &stage,const QString &payload,const QStringList &operations={},
                             const QString &previousOperation={},const QString &previousInput={});
    bool observeMasterDecision(const QString &action,const QJsonObject &args,
                               const QStringList &operations,bool coderAvailable,const QString &payload,
                               bool allowPrefetch=false);
    bool prefetchMasterConsultation(const QString &name,const QStringList &operations,const QString &continuation);
    QString masterDecisionObjective(const QString &payload) const;
    QProcess *decisionServer=nullptr;
    void choose();
    void select(QString id);
    void refresh();
    void send();
    void dispatch(QString actor, QString payload);
    // What one agent turn decided before its request was sent: dispatch (AgentDispatch.cpp) fills it, and
    // handleAgentReply (AgentReply.cpp) handles the answer with it.
    struct AgentTurn{
        QNetworkReply * reply;
        QString id;
        QString actor;
        QJsonArray tools;
        QHash<QString,QString> commands;
        QJsonArray recipients;
        QStringList eligibleCoders;
        QString payload;
        qint64 start;
        bool plus;
        bool local;
        bool deepseek;
        bool claude;
        bool deepSeekRetry;
        bool lengthRetry;
        QString diary;
        QString projectMemory;
        bool localMaster;
        bool memory;
        bool actionDiaryEnabled;
        bool reviewMemory;
        bool condensing;
        qsizetype condenserSummaryBytes;
        QString historyScope;
        bool isolatedReview;
        std::function<void(QString,QString,QString,QString)> live;
        std::function<void(QString,QString,QString)> activity;
        QString runActor;
        int maxOutput;
        std::shared_ptr<LocalChatStream> stream;
        std::function<bool()> isStream;
        QString previous;
        QJsonObject queuedData;   // a call of a sequence (CallSequence.cpp): the response, already parsed, holding it alone
    };
    void handleAgentReply(const AgentTurn &turn);
    // Several operations in one response (CallSequence.cpp): they run one after the other, as replies of the same
    // request, and the agent receives all the results in one message.
    struct CallSequence{
        AgentTurn turn;            // the reply that asked for them
        QJsonArray remaining;      // calls still to run, in order
        QString context;           // the agent's message without its previous result
        QStringList sections;      // one per executed call: its step and result
        QStringList steps;
        QStringList notExecuted;   // dropped when the response was read (after a hand-over or past the limit)
        QString run;               // the call in progress
        QString operation;
        bool restartGoal=false;    // the Master's restart flag before the call in progress
    };
    QHash<QString,CallSequence> callSequences;
    void startCallSequence(const AgentTurn &turn,const QJsonArray &remaining,const QStringList &notExecuted,
                           const QString &operation,bool restartGoal);
    bool continueCallSequence(const QString &actor,const QString &payload);
    void nextSequenceCall(const QString &actor);
    void finishCallSequence(const QString &actor,const QString &stopReason);
    void abandonCallSequences();
    // A read of task source by the Master, inside a message of several results: replaced by the note dispatch gives.
    QString reservedSourceRead(const QString &actor,const QString &result);
    void deliverCallResults(const QString &actor,const QString &context,const QStringList &sections,
                            const QStringList &steps,const QStringList &notExecuted,const QString &stopReason,
                            const QString &heading,bool canRecall);
    // The phases of dispatch after its first checks; each returns false when the turn stops there.
    struct TurnPlan;  // AgentDispatchShared.h
    bool turnModel(TurnPlan &t);
    bool turnTools(TurnPlan &t);
    bool turnContext(TurnPlan &t);
    void turnSend(TurnPlan &t);
    bool taskConfiguration(QJsonObject &data,QString &error);
    QString initialAgentMarkdown(const QString &actor,const QJsonObject &data);
    QString *markdownPreview=nullptr;
    QHash<QString,QString> initialPromptCache;
    int promptCapabilities=-1;
    QString selectCoder(const QStringList &eligibleCoders) const;
    // delegate_parallel (ParallelTasks.cpp): child tasks that run at the same time, collected for the Master.
    QStringList parallelWorkers() const;
    bool parallelAvailable(bool local,const QStringList &eligibleCoders) const;
    int runningTasks() const;
    void startParallelDelegation(const QString &actor,const QString &run,const QJsonObject &args,const QString &payload,
                                 const QStringList &eligibleCoders);
    QString queueChildTask(const QString &parent,int position,const QString &agent,const QString &task,
                           const QJsonObject &data,qint64 budgetShare);
    void finishChildTask(const QString &payload);
    void childTaskEnded(const QString &parent,const QString &child,const QString &state,const QString &reason);
    void collectParallelResults();
    bool waitingChildren=false;
    // Long runs started from a web add-on (AddonRuns.cpp)
    bool prepareAddonRun(const QString &addon,const QString &action,const QJsonObject &options,QJsonObject &plan,QString &error);
    bool startAddonRun(const QString &addon,const QString &action,const QJsonObject &options,QJsonObject &run,QString &error);
    bool stopAddonRun(const QString &addon,QString &error);
    QJsonArray addonRuns(const QString &addon);
    QPointer<QProcess> addonProcess;
    QString addonRunId,addonOutput;
    bool addonStopRequested=false,addonTimedOut=false;
    void publishChat(const QString &actor,const QString &run,const QString &text);
    void showTaskOutcome(const QString &id,const QString &state,const QString &reason={});
    QHash<QString,QString> localModelIds;
    QString reviewGuide, reviewSource, reviewRun, reviewAuthor, assignment;
    bool delegated = false;
    QString approvedRevision;
    void deliver(const QString &agent, const QString &result);
    void assignmentFailed(QString actor,QString run,QString reason);
    void compileSource(QString run, QString source);
    void buildFinished(const QString &run,qint64 start,bool success,const QString &detail);
    void runSubmittedTool(const QString &action,const QJsonObject &launch);
    void requestToolReview();
    void acceptToolSubmission(const QString &reviewer,const QString &verdictRun,int score);
    void localTool(QString action,QString actor,QString id,QJsonObject args,QString payload,QString *queuedResult=nullptr,
                   const QStringList &prefetchOperations={});
    // One operation of localTool, handed to its handler (MemoryTools, FileTools, ToolSubmission, ToolExecution.cpp).
    struct ToolCall{
        QString action,actor,id;
        QJsonObject args;
        QString payload;
        QString *queuedResult;
        QStringList prefetchOperations;
        QString name,error,context;
        std::function<void(bool,QString,const QString &)> finish;  // reports the result to the agent
        bool indexRead;  // a read of TOOL_DEL_PROGETTO.md by the Master, answered from the tool catalog
    };
    void toolRecordProgress(ToolCall &call);
    void toolReadProgress(ToolCall &call);
    void toolWiki(ToolCall &call);
    void toolCards(ToolCall &call);
    bool loadCards(QJsonObject &store) const;
    bool hasCards() const;
    QString assignmentCards(const QString &actor,const QString &assignmentText,const QHash<QString,QString> &commands,qsizetype room) const;
    void toolRecall(ToolCall &call);
    void toolListFiles(ToolCall &call);
    void toolVerifyHtml(ToolCall &call);
    void toolPatchOrVerify(ToolCall &call);
    void toolCatalog(ToolCall &call);
    void toolReadWriteFile(ToolCall &call);
    void toolSubmitSource(ToolCall &call);
    void toolExecute(ToolCall &call);
    bool requestHtmlReview(const QString &actor,const QString &id,const QString &name,const QString &context);
    QJsonArray testedTools();
    QJsonArray privateTools();
    bool importLegacyArtifacts();
    bool publishTool(const QString &name,const QString &revision,const QString &job,
                     const QByteArray &tool,const QByteArray &guide,QString &error);
    bool publishGuide(const QString &name,const QByteArray &guide,QString &error);
    bool archiveRejectedTool(const QString &name);
    static QStringList additionalDocumentExtensions();
    static QStringList webDocumentExtensions();
    static QStringList supportedDocumentExtensions();
    bool loadProjectDocumentExtensions(QJsonArray &formats, QString &error);
    bool loadAgentToolOptions(QJsonObject &options,QString &error);
    bool agentToolAllowed(const QString &actor,const QString &command) const;
    qint64 actionStep(const QString &actor,const QString &run);
    void saveActionResult(const QString &actor,const QString &run,const QString &result);
    void managerChatEvent(const QString &actor,bool response,const QString &value,const QString &details={});
    QStringList taskDocumentExtensions() const;
    bool taskFile(QString name,QString &text,bool write,QString &error,bool projectInput=false,
                  QString *createdName=nullptr,bool allowDocuments=false,
                  const QString *expected=nullptr,QByteArray *raw=nullptr,bool draft=false,int maxTextBytes=0);
    void checkPythonSyntax(const QString &name,const QString &source,std::function<void(QString)> done);
    QHash<QByteArray,QString> pythonSyntaxResults;  // results of finished checks, taken by the resumed call
    // Flow mode (Flow.cpp, docs/FlowChartAgent_Progetto.md): FlowChartAgent writes the project flow, the Manager validates
    // and saves it, then runs it one node at a time.
    bool flowModeActive() const;
    QString flowFolder() const;
    QString taskAssignmentText() const;
    void startFlow();
    QString flowRequest(const QString &refusal,const QJsonObject &previous);
    void flowSubmitted(const QString &id,const QJsonObject &args);
    void flowRefused(const QString &id,const QString &reason,const QJsonObject &flow);
    bool flowRunning() const;
    qint64 flowHistoryFloor() const;
    QString flowNodeContext(const QHash<QString,QString> &commands) const;
    QString flowMeasures(const QString &requested,const QString &actual) const;
    void flowExecute(const QJsonObject &flow,const QJsonArray &nodes,const QStringList &order);
    void flowAdvance(const QString &actor,const QString &id,const QString &context,const QString &opening);
    void flowNodeDone(const QString &actor,const QString &id,const QJsonObject &args,const QString &payload);
    bool flowSaveNode(const QString &node);
    QString flowResolveFile(const QString &name) const;
    QJsonObject flowDefinition() const;
    bool flowValidate(const QJsonObject &flow,const QJsonObject &previous,const QJsonObject &configuration,
                      QJsonArray &nodes,QStringList &order,QSet<QString> &closed,QStringList &issues,bool saved=false);
    bool flowStore(const QJsonObject &flow,const QJsonArray &nodes,const QStringList &order,const QJsonObject &previous,
                   const QSet<QString> &closed,const QJsonObject &record,QStringList &kept,QString &error);
    void flowWaitForApproval(int revision);
    bool flowNeedsUser(const QJsonObject &node) const;
    void flowAskUser(const QString &actor,const QString &id,const QString &summary,const QStringList &passed);
    void flowUserAnswer(const QString &node,const QString &id);
    QJsonObject flowPanelConfiguration();
    QJsonObject flowOverview();
    QJsonArray flowRevisionList();
    bool flowApprove(int revision,QString &error);
    bool flowAnswer(const QString &node,bool approved,const QString &comment,QString &error);
    bool flowRequestRevision(const QString &reason,QString &error);
    bool flowReplace(QJsonObject flow,QString &error,QStringList &issues,QJsonObject &saved);
    void flowAskRevision(const QJsonObject &flow,const QString &reason,const QString &node);
    bool flowOwnsOutput(const QString &name) const;
    void flowClaimOutput(const QString &name);
    void flowEvaluate(const QString &actor,const QString &id,const QString &context,const QString &summary);
    void flowRequestReview(const QString &actor,const QString &id,const QString &context,const QString &summary,
                           const QStringList &passed);
    void flowReviewed(const QString &actor,const QString &id,int score,bool violation,const QString &reason);
    void flowNodeFailed(const QString &actor,const QString &id,const QString &context,const QStringList &failures,
                        const QStringList &passed);
    void flowCloseNode(const QString &actor,const QString &id,const QString &context,const QString &summary,
                       const QStringList &passed);
    QStringList flowCheckClauses(const QJsonObject &node,const QString &summary,QStringList &passed) const;
    // Set by the last taskFile write: it replaced a file this task had created under the same name.
    bool lastTaskFileReplaced=false;
    QString taskDirectory() const;
    QString wheelDirectory;
    QStringList projectFiles() const;
    QMap<QString,QString> projectFileAliases() const;
    QString projectReadPath(const QString &name) const;
    bool registerDocument(const QString &path,const QByteArray &bytes,QJsonObject &reference);
    static constexpr auto projectDocumentsFolder="ProjectDocuments";
    static constexpr auto originalDocumentsFolder="OriginalDocuments";
    static constexpr int importedTextLimit=16*1024*1024;
    static QString pythonExecutable();
    QString archivedProjectDocument(const QString &path) const;
    void startDocumentImport(bool manualOcr=false,QJsonObject ocrOptions={},QByteArray testImage={},
                             std::function<void(bool,QString)> done={});
    QJsonObject loadOcrSettings();
    void showOcrSettings();
    void recognizeOcrPage(QProcess *process,const QJsonObject &options,const QByteArray &image);
    QPointer<QProcess> documentImport;
    QPointer<QNetworkReply> ocrReply;
    struct WorkflowProgress {
        QWidget *page=nullptr;
        QLabel *status=nullptr;
        QProgressBar *bar=nullptr;
        QPlainTextEdit *history=nullptr;
    };
    QPointer<QDialog> progressDialog;
    QTabWidget *progressTabs=nullptr;
    QHash<QString,WorkflowProgress> workflowProgress;
    void showWorkflowProgress();
    void beginWorkflowProgress(const QString &key,const QString &title,const QString &status);
    void updateWorkflowProgress(const QString &key,const QString &status,int completed,int total,const QString &event={});
    void finishWorkflowProgress(const QString &key,const QString &status);
    QLabel *projectDocumentsStatus= nullptr;
    void readProjectDocuments();
    bool indexedProjectDocuments(QStringList &paths);
    static constexpr auto progressDocument="ProjectDocuments/AVANZAMENTO.md";
    bool loadProjectProgress(QString &document,QString &error,bool create=false);
    bool saveProjectProgress(const QString &document,QString &error);
    void closeProjectProgress(bool completed,const QString &state,const QString &reason);
    QString projectProgressContext();
    bool readProjectProgress(const QString &offset,QString &result,QString &error);
    bool recordProjectProgress(const QString &actor,const QString &kind,const QString &note,
                               const QString &evidence,const QString &state,const QString &revision,QString &error);
    bool pinDocuments(const QJsonArray &names,QJsonArray &documents,QString &error);
    QString documentReferences(const QJsonArray &documents) const;
    bool toolFileManifest(const QJsonObject &files,QByteArray &input,QJsonObject &resolved,QString &error,QJsonObject *hashes,
                          QJsonObject *staged=nullptr);
    QString revisionRequest(const QString &result);
    void collectToolFiles(const QString &folder,const QSet<QString> &ignored,const QString &actor,const QString &id,
                          const QString &tool,QStringList &saved,QStringList &skipped,QStringList *requested=nullptr);
    static constexpr auto wikiFolder="Wiki";
    struct WikiSettings {
        int summaryTarget=1200;
        int summaryLimit=1400;
        int quoteLimit=500;
        int pageChars=4200;
        int observationLimit=800;
        int publicationAttempts=2;
        int relatedLinks=12;
        int sourcesPerUpdate=0;
        int tokenBudget=0;
        bool includeTaskFiles=true;
        // Web research (WikiResearch.cpp): AgentWiki searches and reads the web and publishes topic notes.
        bool webResearch=false;
        QString searchService=QStringLiteral("Tavily");
        int searchesPerRun=30;
        int pagesPerRun=40;
        int resultsPerSearch=8;
        int topicChars=8000;
        int researchTokenBudget=0;  // per web research run; 0: tokenBudget, and if that is 0 too the project budget
        QString researchBrief;
        static WikiSettings fromJson(const QJsonObject &values);
        QJsonObject toJson() const;
    };
    bool loadWikiSettings(WikiSettings &settings);
    bool saveWikiSettings(const WikiSettings &settings);
    void showWikiSettings();
    void enqueueWiki();
    // Queues a Wiki update of the sources not yet published: 1 queued, 0 nothing to do (message says why), -1 error.
    int queueWikiUpdate(QString &message,QString *queued=nullptr);
    void openWikiFolder();
    void showWikiBrowser();
    bool readWikiNote(const QString &path,QString &text,QString &error);
    bool readWikiPage(const QString &path,const QString &offset,QString &result,QString &error);
    bool searchWiki(const QString &query,qint64 offset,QJsonArray &matches,qint64 &next,QString &error);
    bool scanWiki(QJsonArray &pending,int &skipped,QString &error,bool includeTaskFiles=true);
    bool refreshWikiIndex(QString &error);
    bool wikiIndexMarkdown(QString &text,QString &error);
    bool refreshWikiNoteHeaders();
    QStringList wikiPublishedPaths() const;
    void continueWiki();
    void wikiTool(const QString &action,const QString &run,const QJsonObject &args,const QString &payload);
    // Web research of AgentWiki (WikiResearch.cpp).
    bool queueWikiResearch(const QString &brief,int tokenBudget,QString &error,QString *queued=nullptr);
    void startWikiResearch();
    // The research runs of the same assignment that ended without completing, newest first: what they published and
    // the pages they saved, so that the new run continues from there (WikiResearch.cpp).
    QString previousResearchRuns(const QString &briefDigest,int &count);
    // The state of the web research run in progress, for AgentWiki: notes published, searches and pages used, tokens
    // left; near the end of the budget, the request to publish and finish (WikiResearch.cpp).
    QString researchStatus(const QHash<QString,QString> &commands);
    void wikiResearchTool(const QString &action,const QString &run,const QJsonObject &args,const QString &payload);
    void estimateTool(const QString &actor,const QString &run,const QJsonObject &args,const QString &payload);
    // DECISIONI.json: the decision profiles of the project, checked, as a JSON list (empty when the file is missing).
    bool loadDecisionProfiles(QJsonArray &profiles,QString &error) const;
    // decide: an agent asks the local decision model with one of the project's profiles (DecisionProfiles.h).
    void decideTool(const QString &actor,const QString &run,const QJsonObject &args,const QString &payload);
    struct DecisionRun{QList<DecisionProfiles::Answer> answers;QStringList models;qint64 elapsedMs=0;QString error;};
    void runDecisionProfile(const DecisionProfiles::Profile &profile,const QJsonObject &input,bool forTask,QObject *context,
                            std::function<void(const DecisionRun &)> done);
    // The profiles page (DecisionProfilesPage.cpp and the dashboard): read, save, enable decide, test.
    QJsonObject decisionProfilesOverview();
    void showDecisionProfiles(QWidget *parent);
    bool saveDecisionProfiles(const QJsonArray &profiles,QString &error);
    bool setDecideEnabled(const QString &agent,bool enabled,QString &error);
    void testDecisionProfile(const QJsonObject &profile,const QJsonObject &input,QObject *context,
                             std::function<void(const QString &text,const QString &error)> done);
    void researchFetch(QUrl url,int redirects,const QString &run,const QString &context,const QString &requested);
    QString searchKey(const QString &service);
    QStringList researchNotePaths() const;
    void unlock(bool success=false);
    // Per-task working folders (PythonEnvs/<task>, asm-build/<task>) of a task that can no longer resume.
    void removeTaskFolders(const QString &task);
    void removeFinishedTaskFolders();
    void contextRecallWarning(const QString &actor,const QString &run,qint64 step);
    QTabWidget *tabs = nullptr;
    QComboBox *history = nullptr;
    QTableWidget *historyRows = nullptr;
    QLabel *historySummary = nullptr;
    void loadHistory();
    void showHistory();
    void lockInputs(bool locked);
    ProjectPanel *coordinator=nullptr;
    QHash<QString,ProjectPanel*> active;
    QSpinBox *slotLimit= nullptr;
    QComboBox *jobs= nullptr;
    QPushButton *continueRequest= nullptr;
    std::unique_ptr<QLockFile> projectLock;
    QJsonObject snapshot;
    QPointer<QNetworkReply> pendingReply;
    QPointer<QProcess> pendingProcess;
    bool cancelled=false;
    std::function<void()> pausedRequest;
    QString pausedActor, pausedRun;
    void handleManagerRequest(const QString &actor,const QString &run,const QString &preview,std::function<void()> execute);
    void continueManagerRequest();
    void continueManagerRequestFor(const QString &id);
    void enqueue();
    bool prepareMasterJob(QJsonObject &data,QString &error);
    bool queueProjectJob(const QString &role,QJsonObject data,int tokenBudget=0,QString *queuedId=nullptr);
    void pump();
    void updateJobs();
    void cancelJob();
    void cancelJobById(const QString &id);
    void resumeJob();
    bool resumeJobById(const QString &id);
    bool storeJob(QString id,QString &text,bool write);
    bool protectedFile(QString id,QString path,QString &text,bool write);
    bool checkpoint(QString phase,QString actor,QString payload);
    bool checkpointCall(const QString &actor,const QString &payload,const QString &action,const QString &id,
                        const QJsonObject &args,const QStringList &prefetchOperations);
    bool taskEffect(const QString &effect,QJsonObject &result);
    bool recordTaskEffect(const QString &effect,const QJsonObject &result);
    QString taskId;
    QElapsedTimer taskClock;
    bool buildFailed=false;
    bool taskBlocked=false;
    QString taskFailureReason;
    void blockTask(QString actor,QString run,QString reason);
    void timeline(QString type,QString actor,QString operation={},QVariantMap fields={});
};













