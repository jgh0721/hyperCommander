hc_add_git_test(core SOURCES core/tstGitCore.cpp
    ../../UniqueLibs/jobs/fileJobService.cpp ../../UniqueLibs/storageProviders.cpp
    ../../UniqueLibs/nativeWritableStorage.cpp ../../UniqueLibs/archive/creationPlan.cpp
    ../../commonLibs/operations/fileOperation.cpp
    LIBRARIES hc_git Qt6::Widgets Qt6::Concurrent Advapi32 Shell32 Ole32)
target_include_directories(hc_git_core_tests PRIVATE "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin" "${PROJECT_SOURCE_DIR}/tests")
target_precompile_headers(hc_git_core_tests PRIVATE ../stdafx.h)
if(TARGET hc_viewer_qt)
    target_link_libraries(hc_git_core_tests PRIVATE hc_viewer_qt hc_tag_fields)
else()
    # 독립 시험에서도 실제 작업 관리자와 복구 기록 구현으로 복사를 검증한다.
    target_sources(hc_git_core_tests PRIVATE
        ../../commonLibs/meta/journalStore.cpp
        ../../UniqueLibs/document/sqlite/sqliteConnection.cpp ../../UniqueLibs/document/sqlite/sqliteRuntime.cpp
        ../../commonLibs/operations/jobScheduler.cpp
        ../../UniqueLibs/qtJobJournal.cpp ../../UniqueLibs/qtItemOutcomeStore.cpp
        ../../UniqueLibs/qtDurableOutcomes.cpp ../../UniqueLibs/qtPagedStorage.cpp)
    target_link_libraries(hc_git_core_tests PRIVATE "$<TARGET_LINKER_FILE_DIR:Qt6::Core>/sqlite3$<$<CONFIG:Debug>:d>.lib" delayimp)
    target_link_options(hc_git_core_tests PRIVATE "/DELAYLOAD:sqlite3$<$<CONFIG:Debug>:d>.dll")
endif()
