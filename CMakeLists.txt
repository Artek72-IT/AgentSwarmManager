cmake_minimum_required(VERSION 3.21)
project(AgentSwarmManager VERSION 0.6 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
# The Qt release the build uses: 6.12.0 for the published builds; the CI passes the release it can install.
set(ASM_QT_VERSION 6.12.0 CACHE STRING "Exact Qt 6 release to build with")
find_package(Qt6 ${ASM_QT_VERSION} EXACT REQUIRED COMPONENTS Widgets Network Sql)
find_package(Qt6CorePrivate ${ASM_QT_VERSION} EXACT REQUIRED)
qt_add_executable(AgentSwarmManager WIN32 main.cpp Credentials.cpp ChatGPTPlus.cpp Scheduler.cpp LocalSettings.cpp LocalServer.cpp ProjectPanel.cpp ProjectOpen.cpp TaskTimeline.cpp AgentDispatch.cpp AgentTools.cpp AgentContext.cpp AgentReply.cpp CallSequence.cpp TaskControl.cpp PrivateAgents.cpp ApiTasks.cpp ProjectDocuments.cpp TaskFiles.cpp ToolPublishing.cpp LocalTool.cpp MemoryTools.cpp FileTools.cpp ToolSubmission.cpp ToolExecution.cpp ProjectWiki.cpp DocumentImport.cpp DocumentOcr.cpp WorkflowProgress.cpp ManagerApi.cpp)
target_sources(AgentSwarmManager PRIVATE ExperimentChecks.cpp DecisionModels.cpp DecisionProfiles.cpp DecisionProfilesPage.cpp ParallelTasks.cpp
    AddonRuns.cpp ManagerCommandQueue.cpp ProcessJob.cpp FlowSpec.cpp Flow.cpp ProviderRequest.cpp OperationCatalog.cpp PromptContext.cpp PromptHistory.cpp CallValidation.cpp ReadTools.cpp TestHooks.cpp RecurringSchedule.cpp RecurringTasks.cpp ProjectReset.cpp McpFiles.cpp ManagerMcpConfig.cpp Toolchain.cpp WebAddons.cpp WebResearch.cpp WikiResearch.cpp Cards.cpp ProjectCards.cpp)
set_target_properties(AgentSwarmManager PROPERTIES AUTOUIC ON
    AUTOUIC_SEARCH_PATHS "${CMAKE_CURRENT_SOURCE_DIR}/forms")
target_sources(AgentSwarmManager PRIVATE
    forms/Manager.ui forms/ManagerLog.ui forms/ProjectPanel.ui
    forms/Credentials.ui forms/LocalSettings.ui forms/OcrSettings.ui forms/WikiSettings.ui
    forms/WorkflowProgress.ui forms/WorkflowProgressPage.ui forms/ManagerApiSettings.ui forms/DecisionModels.ui
)
target_link_libraries(AgentSwarmManager PRIVATE Qt6::Widgets Qt6::Network Qt6::Sql Qt6::CorePrivate crypt32 bcrypt advapi32 userenv dxgi)
qt_add_executable(ManagerMcpBridge ManagerMcpBridge.cpp)
target_link_libraries(ManagerMcpBridge PRIVATE Qt6::Core Qt6::Network)
# Checks of the Job Object that confines agent processes: build it and run build/ProcessJobTest.exe.
qt_add_executable(ProcessJobTest tests/processjob/ProcessJobTest.cpp ProcessJob.cpp)
target_link_libraries(ProcessJobTest PRIVATE Qt6::Core Qt6::Network advapi32 userenv)
set_target_properties(ProcessJobTest PROPERTIES EXCLUDE_FROM_ALL ON)
# A stand-in for llama.exe, used by tests/localmodel/local_model_check.py. In its own folder: no Manager must find it.
qt_add_executable(FakeLlama tests/localmodel/FakeLlama.cpp)
target_link_libraries(FakeLlama PRIVATE Qt6::Core Qt6::Network)
set_target_properties(FakeLlama PROPERTIES EXCLUDE_FROM_ALL ON OUTPUT_NAME llama RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/testtools")
# Checks of the project flow schema and validator: build it and run build/FlowSpecTest.exe from the repository folder.
qt_add_executable(FlowSpecTest tests/flow/FlowSpecTest.cpp FlowSpec.cpp)
target_link_libraries(FlowSpecTest PRIVATE Qt6::Core)
set_target_properties(FlowSpecTest PROPERTIES EXCLUDE_FROM_ALL ON)
# Checks of the provider request rules (ProviderRequest.cpp): build it and run build/ProviderRequestTest.exe.
qt_add_executable(ProviderRequestTest tests/provider/ProviderRequestTest.cpp ProviderRequest.cpp)
target_link_libraries(ProviderRequestTest PRIVATE Qt6::Core Qt6::Network)
set_target_properties(ProviderRequestTest PROPERTIES EXCLUDE_FROM_ALL ON)
# Checks of the operation aliases and catalog (OperationCatalog.cpp): build it and run build/OperationCatalogTest.exe.
qt_add_executable(OperationCatalogTest tests/provider/OperationCatalogTest.cpp OperationCatalog.cpp)
target_link_libraries(OperationCatalogTest PRIVATE Qt6::Core)
set_target_properties(OperationCatalogTest PROPERTIES EXCLUDE_FROM_ALL ON)
# Checks of the prompt building blocks (PromptContext.cpp): build it and run build/PromptContextTest.exe.
qt_add_executable(PromptContextTest tests/provider/PromptContextTest.cpp PromptContext.cpp)
target_link_libraries(PromptContextTest PRIVATE Qt6::Core)
set_target_properties(PromptContextTest PROPERTIES EXCLUDE_FROM_ALL ON)
# Checks of the step history in the prompt (PromptHistory.cpp): build it and run build/PromptHistoryTest.exe.
qt_add_executable(PromptHistoryTest tests/provider/PromptHistoryTest.cpp PromptHistory.cpp PromptContext.cpp)
target_link_libraries(PromptHistoryTest PRIVATE Qt6::Core)
set_target_properties(PromptHistoryTest PROPERTIES EXCLUDE_FROM_ALL ON)
# Checks of the rules applied to the calls in a model response (CallValidation.cpp): run build/CallValidationTest.exe.
qt_add_executable(CallValidationTest tests/provider/CallValidationTest.cpp CallValidation.cpp)
target_link_libraries(CallValidationTest PRIVATE Qt6::Core)
set_target_properties(CallValidationTest PROPERTIES EXCLUDE_FROM_ALL ON)
# Checks of the read-only operations' text rules (ReadTools.cpp): build it and run build/ReadToolsTest.exe.
qt_add_executable(ReadToolsTest tests/provider/ReadToolsTest.cpp ReadTools.cpp)
target_link_libraries(ReadToolsTest PRIVATE Qt6::Core)
set_target_properties(ReadToolsTest PROPERTIES EXCLUDE_FROM_ALL ON)
# Checks of the recurring task rules (RecurringSchedule.cpp): build it and run build/RecurringScheduleTest.exe.
qt_add_executable(RecurringScheduleTest tests/provider/RecurringScheduleTest.cpp RecurringSchedule.cpp)
target_link_libraries(RecurringScheduleTest PRIVATE Qt6::Core)
set_target_properties(RecurringScheduleTest PROPERTIES EXCLUDE_FROM_ALL ON)
# Checks of the project card rules (Cards.cpp): build it and run build/CardsTest.exe.
qt_add_executable(CardsTest tests/provider/CardsTest.cpp Cards.cpp)
target_link_libraries(CardsTest PRIVATE Qt6::Core)
set_target_properties(CardsTest PROPERTIES EXCLUDE_FROM_ALL ON)
# Checks of the project file rules for MCP clients (McpFiles.cpp): build it and run build/McpFilesTest.exe.
qt_add_executable(McpFilesTest tests/provider/McpFilesTest.cpp McpFiles.cpp)
target_link_libraries(McpFilesTest PRIVATE Qt6::Core)
set_target_properties(McpFilesTest PROPERTIES EXCLUDE_FROM_ALL ON)
# Checks of where the C++ tool compiler and Qt SDK are found (Toolchain.cpp): build it and run build/ToolchainTest.exe.
qt_add_executable(ToolchainTest tests/provider/ToolchainTest.cpp Toolchain.cpp)
target_link_libraries(ToolchainTest PRIVATE Qt6::Core)
set_target_properties(ToolchainTest PROPERTIES EXCLUDE_FROM_ALL ON)
# Checks of the web add-on rules (WebAddons.cpp): build it and run build/WebAddonsTest.exe.
qt_add_executable(WebAddonsTest tests/provider/WebAddonsTest.cpp WebAddons.cpp)
target_link_libraries(WebAddonsTest PRIVATE Qt6::Core)
set_target_properties(WebAddonsTest PROPERTIES EXCLUDE_FROM_ALL ON)
# Checks of the decision profiles of DECISIONI.json (DecisionProfiles.cpp): build it and run build/DecisionProfilesTest.exe.
qt_add_executable(DecisionProfilesTest tests/provider/DecisionProfilesTest.cpp DecisionProfiles.cpp)
target_link_libraries(DecisionProfilesTest PRIVATE Qt6::Core)
set_target_properties(DecisionProfilesTest PROPERTIES EXCLUDE_FROM_ALL ON)

# Checks of the web research helpers of AgentWiki (WebResearch.cpp): build it and run build/WebResearchTest.exe.
qt_add_executable(WebResearchTest tests/provider/WebResearchTest.cpp WebResearch.cpp)
target_link_libraries(WebResearchTest PRIVATE Qt6::Core Qt6::Network)
set_target_properties(WebResearchTest PROPERTIES EXCLUDE_FROM_ALL ON)
get_filename_component(asm_qt_sdk "${Qt6Core_DIR}/../../.." ABSOLUTE)
# The compiler and Qt this build used: the fallback for the agents' C++ tools when no sdk/ or mingw64/ folder sits
# beside the executable (Toolchain.cpp; release packages carry their own).
get_filename_component(asm_build_cxx_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
set_property(SOURCE Toolchain.cpp APPEND PROPERTY COMPILE_DEFINITIONS ASM_QT_SDK="${asm_qt_sdk}" ASM_BUILD_CXX_BIN="${asm_build_cxx_bin}")
if(WIN32 AND EXISTS "${asm_qt_sdk}/bin/windeployqt.exe")
    get_filename_component(asm_compiler_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    add_custom_command(TARGET AgentSwarmManager POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E env "PATH=${asm_qt_sdk}/bin;${asm_compiler_bin};$ENV{PATH}"
            "${asm_qt_sdk}/bin/windeployqt.exe" --qtpaths "${asm_qt_sdk}/bin/qtpaths.exe"
            --no-translations --compiler-runtime --include-plugins qwindows,qoffscreen,qsqlite
            "$<TARGET_FILE:AgentSwarmManager>"
        COMMENT "Deploying Qt runtime and plugins beside AgentSwarmManager"
        VERBATIM
    )
endif()

qt_add_resources(AgentSwarmManager protocol PREFIX "/" FILES ModelliAI.json LivelliCalcolo.json)
qt_add_resources(AgentSwarmManager dashboard PREFIX "/" FILES web/index.html web/dashboard.css web/dashboard.js web/i18n.js)
qt_add_resources(AgentSwarmManager document_import PREFIX "/" FILES templates/import_project_documents.py)
# templates/ is the only source of the defaults: the copies in the build folder are always overwritten, and editing a
# template makes CMake reconfigure on the next build. The Manager copies them into a project only when the project does
# not have its own file yet, so per-project customizations (PrivateAgents/*.md, TOOL_AGENTI.json) are never touched.
configure_file(templates/TOOL_AGENTI.json "${CMAKE_CURRENT_BINARY_DIR}/templates/TOOL_AGENTI.json" COPYONLY)
set(agent_templates
    AgentMaster.default.md
    AgentCoder.default.md
    AgentInspector.default.md
    AgentWorker.default.md
    AgentWiki.default.md
    CondenserAgent.default.md
    FlowChartAgent.default.md
)
foreach(template IN LISTS agent_templates)
    configure_file("templates/${template}" "${CMAKE_CURRENT_BINARY_DIR}/tamplates/${template}" COPYONLY)
endforeach()
