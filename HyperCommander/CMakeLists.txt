# Find includes in the build directories
set(CMAKE_INCLUDE_CURRENT_DIR ON)

add_compile_definitions( QT_NO_DEPRECATED_WARNINGS )

include( ../UniqueLibs/build.common.cmake )

include( ../commonLibs/commonLibs.cmake )
include( ../externalLibs/externalLibs.cmake )

include_directories( ${CMAKE_CURRENT_LIST_DIR}/Modules )
include_directories( ${CMAKE_CURRENT_LIST_DIR}/UIs )

set(HC_TAG_TS "${PROJECT_SOURCE_DIR}/translations/hypercommander_tag_en.ts")
set(HC_TAG_QM_DIR "${CMAKE_BINARY_DIR}/$<CONFIG>/Libs/translations")
set(HC_TAG_QM "${HC_TAG_QM_DIR}/hypercommander_tag_en.qm")
add_custom_target(hc_tag_lupdate
    COMMAND "${HC_QT_ROOT}/bin/lupdate.exe" "${PROJECT_SOURCE_DIR}/UniqueLibs/tag"
        "${PROJECT_SOURCE_DIR}/UniqueLibs/automation" "${PROJECT_SOURCE_DIR}/UniqueLibs/errorPresentation.hpp"
        "${PROJECT_SOURCE_DIR}/UniqueLibs/indexSearchSession.hpp"
        -extensions cpp,hpp -source-language ko -target-language en -locations none -no-obsolete -ts "${HC_TAG_TS}"
    VERBATIM)
add_custom_command(OUTPUT "${HC_TAG_QM}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${HC_TAG_QM_DIR}"
    COMMAND "${HC_QT_ROOT}/bin/lrelease.exe" -nounfinished "${HC_TAG_TS}" -qm "${HC_TAG_QM}"
    DEPENDS "${HC_TAG_TS}" VERBATIM)
add_custom_target(hc_tag_translation DEPENDS "${HC_TAG_QM}")

set(HC_TAG_SERVICES MUSICBRAINZ ACOUSTID COVERART DISCOGS TMDB TVDB KMDB PLEX LRCLIB KMAS YES24)
# The comic services work only with a key of the user.
option(HC_TAG_KMAS "Enable KMAS comic lookup" ON)
option(HC_TAG_YES24 "Enable YES24 comic lookup" ON)
foreach(Service IN LISTS HC_TAG_SERVICES)
    option(HC_TAG_${Service} "Enable approved HyperTag ${Service} lookup" OFF)
    set_property(SOURCE ../UniqueLibs/tag/online/servicePolicy.cpp APPEND PROPERTY
        COMPILE_DEFINITIONS "HC_TAG_${Service}=$<BOOL:${HC_TAG_${Service}}>")
endforeach()
set_property(SOURCE ../UniqueLibs/tag/online/servicePolicy.cpp APPEND PROPERTY
    COMPILE_DEFINITIONS "HC_TAG_VERSION=\"${HC_PRODUCT_VERSION}\"")
# Keep values out of compiler command lines and MSBuild logs.
include("${PROJECT_SOURCE_DIR}/cmake/HyperTagKeys.local.cmake" OPTIONAL)
set(TagKeyDefinitions "")
foreach(Service IN ITEMS ACOUSTID TVDB)
    if(HC_TAG_${Service})
        if("${HC_${Service}_APP_KEY}" STREQUAL "")
            message(WARNING "HC_${Service}_APP_KEY is empty. Enter the app key in Online Services settings.")
        else()
            string(HEX "${HC_${Service}_APP_KEY}" KeyBytes)
            string(REGEX REPLACE "(..)" "\\\\x\\1" KeyBytes "${KeyBytes}")
            string(APPEND TagKeyDefinitions "#define HC_${Service}_APP_KEY \"${KeyBytes}\"\n")
        endif()
    endif()
endforeach()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/hyperTagKeys.hpp" CONTENT "${TagKeyDefinitions}" @ONLY)
set_property(SOURCE ../UniqueLibs/tag/online/servicePolicy.cpp APPEND PROPERTY COMPILE_DEFINITIONS HC_TAG_LOCAL_KEYS)

# Older build trees cached an empty path before the approved logo shipped.
if(NOT HC_TAG_TMDB_LOGO)
    set(HC_TAG_TMDB_LOGO "${CMAKE_CURRENT_SOURCE_DIR}/Resources/tag/tmdb-logo.svg"
        CACHE FILEPATH "Approved local TMDB logo" FORCE)
endif()
if(HC_TAG_TMDB AND (NOT EXISTS "${HC_TAG_TMDB_LOGO}" OR IS_DIRECTORY "${HC_TAG_TMDB_LOGO}"))
    message(FATAL_ERROR "HC_TAG_TMDB requires an approved local HC_TAG_TMDB_LOGO")
endif()

set(PROJECT_SOURCES
        ../UniqueLibs/remote/peer/host/host.cpp
        ../UniqueLibs/document/rst/sphinxBuilders.cpp
        ../UniqueLibs/tag/online/servicePolicy.cpp
        ../UniqueLibs/tag/online/servicePolicy.hpp
        ../UniqueLibs/tag/online/lookupClient.cpp
        ../UniqueLibs/tag/online/lookupClient.hpp
        ../UniqueLibs/tag/online/plexPinDialog.cpp
        ../UniqueLibs/tag/online/plexPinDialog.hpp
        ../UniqueLibs/tag/online/lyricsLookup.cpp
        ../UniqueLibs/tag/online/lyricsLookup.hpp
        ../UniqueLibs/tag/lyricsPage.cpp
        ../UniqueLibs/tag/lyricsPage.hpp
        ../UniqueLibs/tag/workInfoDialog.cpp
        ../UniqueLibs/tag/workInfoDialog.hpp
        ../UniqueLibs/tag/online/workExport.cpp
        ../UniqueLibs/tag/online/workExport.hpp
        ../UniqueLibs/tag/online/musicBrainz.cpp
        ../UniqueLibs/tag/online/musicBrainz.hpp
        ../UniqueLibs/tag/tagLookupDialog.cpp
        ../UniqueLibs/tag/tagLookupDialog.hpp
        cmnConfig.hpp
        HyperCommander.cpp
        HyperCommander.hpp
        HyperCommander.qrc
        main.cpp
        resource.h
        stdafx.h
)

set(PROJECT_MODULE_SRC
        Modules/mdlFileEngine.cpp
        Modules/mdlFileEngine.hpp
        Modules/mdlFileModel.cpp
        Modules/mdlFileModel.hpp
        Modules/mdlFileOperation.cpp
        Modules/mdlFileOperation.hpp
        Modules/mdlFileSystem.cpp
        Modules/mdlFileSystem.hpp
)

set(PROJECT_UI_SRC
        UIs/itemSelectionController.cpp
        UIs/itemSelectionController.hpp
        ../UniqueLibs/itemSelection.hpp
        UIs/Components/cmpView.cpp
        UIs/Components/cmpViewGrouping.cpp
        UIs/Components/cmpView.hpp
        UIs/Components/cmpSystemView.cpp
        UIs/Components/cmpSystemView.hpp
        UIs/Components/treeBranchStyle.hpp
        UIs/registryImportDialog.cpp
        UIs/registryImportDialog.hpp
        UIs/registryBatchDialog.cpp
        UIs/registryBatchDialog.hpp
        UIs/Components/cmpEnvironmentView.cpp
        UIs/Components/cmpEnvironmentView.hpp
        UIs/Components/cmpEnvironmentDetailView.cpp
        UIs/Components/cmpEnvironmentDetailView.hpp
        ../UniqueLibs/system/environmentCommands.cpp
        ../UniqueLibs/system/environmentCommands.hpp
        UIs/Components/cmpRegistryView.cpp
        UIs/Components/cmpRegistryView.hpp
        UIs/Components/cmpRegistryDetailView.cpp
        UIs/Components/cmpRegistryDetailView.hpp
        UIs/Components/choiceButton.hpp
        UIs/Components/detailClose.hpp
        UIs/Components/detailParts.hpp
        UIs/Components/registryNameOverlay.cpp
        UIs/Components/registryNameOverlay.hpp
        UIs/Components/registryGridState.cpp
        UIs/Components/registryGridState.hpp
        UIs/Components/registryLocationMenu.cpp
        UIs/Components/registryLocationMenu.hpp
        UIs/systemDialogs.cpp
        UIs/processInspectionTabs.cpp
        UIs/processInspectionTabs.hpp
        UIs/systemDialogs.hpp
        UIs/processServiceSettingsPage.hpp
        UIs/Components/thumbnailModel.cpp
        UIs/Components/thumbnailModel.hpp
        UIs/Components/thumbnailSettings.hpp
        UIs/keyboardSettingsPage.hpp
        UIs/themeSettingsPage.hpp
        UIs/menuBarSettingsPage.hpp
        UIs/commandSelector.hpp
        UIs/thumbnailSettingsPage.hpp
        UIs/Components/filePanelSettings.hpp
        UIs/fileToolsDialogs.cpp
        UIs/batchRenameDialog.cpp
        UIs/renameHistoryDialog.cpp
        UIs/fileToolsDialogs.hpp
        UIs/permissionDialogs.hpp
        ../UniqueLibs/permissionService.hpp
        ../UniqueLibs/archiveExtractJob.cpp
        ../UniqueLibs/archiveExtractJob.hpp
        ../UniqueLibs/fileBatchOperations.hpp
        UIs/linkCreationDialog.cpp
        ../UniqueLibs/linkCreation.cpp
        UIs/dialogShell.cpp
        UIs/nativePathCompletion.cpp
        UIs/nativePathCompletion.hpp
        UIs/fileLockDialog.cpp
        UIs/fileLockDialog.hpp
        UIs/dialogShell.hpp
        UIs/settingsDraft.hpp
        ../UniqueLibs/settings/singleInstance.hpp
        UIs/fileColorRulesPage.hpp
        ../UniqueLibs/settings/fileColorRules.hpp
        UIs/cmnUiUtils.cpp
        UIs/cmnUiUtils.hpp
        UIs/cmpPanel.cpp
        UIs/bookService.hpp
        UIs/bookService.cpp
        UIs/bookBinding.cpp
        UIs/cmpPanelBooks.cpp
        UIs/cmpPanelGit.cpp
        UIs/cmpPanelRemote.cpp
        UIs/cmpPanelTabs.cpp
        UIs/cmpPanelPeer.cpp
        UIs/cmpPanelTerminal.cpp
        UIs/cmpPanelDocument.cpp
        UIs/cmpPanelPlugin.cpp
        UIs/unixModeDialog.hpp
        UIs/unixModeDialog.cpp
        UIs/dlgMainTerminal.cpp
        UIs/dlgMainPeer.cpp
        UIs/panelSet.cpp
        UIs/panelSet.hpp
        UIs/panelTree.cpp
        UIs/panelTree.hpp
        UIs/soloMode.cpp
        UIs/tabGroupDialogs.cpp
        UIs/tabGroupDialogs.hpp
        UIs/tabManager.cpp
        UIs/tabManager.hpp
        UIs/panelCommands.cpp
        UIs/panelCommands.hpp
        UIs/tabTransfer.cpp
        UIs/tabTransfer.hpp
        UIs/workspaceDrafts.cpp
        UIs/workspaceDrafts.hpp
        UIs/appWindows.cpp
        UIs/appWindowsClose.cpp
        UIs/appWindowsRestore.cpp
        UIs/appWindows.hpp
        UIs/workspaceList.cpp
        UIs/workspaceList.hpp
        UIs/workspaceManager.cpp
        UIs/workspaceManager.hpp
        UIs/workspacePage.cpp
        UIs/workspacePage.hpp
        UIs/workspaceUi.cpp
        UIs/workspaceUi.hpp
        UIs/tabPopups.cpp
        UIs/tabPopups.hpp
        UIs/tabSettingsPage.cpp
        UIs/tabSettingsPage.hpp
        UIs/soloMode.hpp
        UIs/soloTabBar.cpp
        UIs/soloTabBar.hpp
        UIs/previewToolBar.cpp
        UIs/previewToolBar.hpp
        UIs/previewFullscreen.cpp
        UIs/previewFullscreen.hpp
        UIs/soloSettingsPage.cpp
        UIs/soloSettingsPage.hpp
        ../UniqueLibs/previewDocumentKey.hpp
        ../UniqueLibs/soloSettings.hpp
        UIs/Components/documentPage.cpp
        UIs/Components/documentPage.hpp
        UIs/Components/terminalPage.cpp
        UIs/Components/terminalPage.hpp
        UIs/cmpPanelRecycle.cpp
        UIs/recycleBar.cpp
        UIs/recycleBar.hpp
        UIs/dlgRecycle.cpp
        UIs/dlgRecycle.hpp
        UIs/cmpPanel.hpp
        UIs/cmpPanel.ui
        UIs/panelPathBar.cpp
        UIs/panelPathBar.hpp
        UIs/cmpViewer.cpp
        UIs/cmpViewer.hpp
        UIs/cmpViewer.ui
        UIs/dlgExternalConfigure.cpp
        UIs/dlgExternalConfigure.hpp
        UIs/dlgExternalConfigure.ui
        UIs/dlgExternalConfigure_Item.cpp
        UIs/dlgExternalConfigure_Item.hpp
        UIs/dlgExternalConfigure_Item.ui
        UIs/dlgFavoriteDir.cpp
        UIs/dlgFavoriteDir.hpp
        UIs/dlgFavoriteDir.ui
        UIs/dlgMain.cpp
        UIs/dlgMain.hpp
        UIs/dlgMain.ui
        UIs/dlgOpts.cpp
        UIs/fontSettingsPage.cpp
        UIs/fontSettingsPage.hpp
        UIs/settingsSearch.cpp
        UIs/settingsSearch.hpp
        UIs/osIntegrationSettings.cpp
        UIs/osIntegrationSettings.hpp
        UIs/columnProfileSync.cpp
        UIs/columnProfileSync.hpp
        UIs/dlgOpts.hpp
        UIs/dlgOpts.ui
        UIs/audioTitleWidget.cpp
        UIs/audioTitleWidget.hpp
        UIs/audioPopover.cpp
        UIs/audioPopover.hpp
        UIs/audioSettingsPage.cpp
        UIs/audioSettingsPage.hpp
        UniqueLibs/uiComboBoxWidget.cpp
        UniqueLibs/uiComboBoxWidget.hpp
)

set(UNIQUELIBS_SRC
        ../UniqueLibs/qtPagedStorage.cpp
        ../UniqueLibs/qtPagedStorage.hpp
        ../commonLibs/storage/entryIndex.hpp
        ../UniqueLibs/qtItemOutcomeStore.cpp
        ../UniqueLibs/qtItemOutcomeStore.hpp
        ../commonLibs/operations/itemOutcomeStore.hpp
        ../UniqueLibs/columnNativeFields.cpp
        ../UniqueLibs/columnNativeFields.hpp
        ../UniqueLibs/columnPluginFields.cpp
        ../UniqueLibs/commandPluginFiles.cpp
        ../UniqueLibs/plugin/wfxMount.hpp
        ../UniqueLibs/plugin/wfxMount.cpp
        ../UniqueLibs/plugin/wfxPictures.hpp
        ../UniqueLibs/plugin/wfxPictures.cpp
        ../UniqueLibs/columnPluginFields.hpp
        ../commonLibs/storage/search.cpp
        ../commonLibs/storage/search.hpp
        ../UniqueLibs/qtSearch.cpp
        ../UniqueLibs/qtSearch.hpp
        ../commonLibs/commands/automation.cpp
        ../commonLibs/commands/automation.hpp
        ../commonLibs/scripting/scriptApi.hpp
        ../UniqueLibs/qtAutomation.cpp
        ../UniqueLibs/automation/ruleRunner.cpp
        ../UniqueLibs/automation/ruleDocument.cpp
        ../UniqueLibs/automation/ruleDialog.cpp
        ../UniqueLibs/automation/backgroundController.cpp
        ../UniqueLibs/automation/ruleWatch.cpp
        ../UniqueLibs/automation/ruleScheduler.cpp
        ../UniqueLibs/automation/planPreview.cpp
        ../UniqueLibs/automation/planExecutor.cpp
        ../UniqueLibs/qtAutomationCompiler.cpp
        ../UniqueLibs/qtAutomationLibrary.cpp
        ../UniqueLibs/qtAutomation.hpp
        ../UniqueLibs/qtWorkspaceRestore.cpp
        ../UniqueLibs/fileContainerOpen.cpp ../UniqueLibs/fileContainerOpen.hpp
        ../UniqueLibs/qtWorkspaceRestore.hpp
        ../UniqueLibs/qtDirectoryTracker.cpp
        ../UniqueLibs/qtDirectoryTracker.hpp
        ../UniqueLibs/qtPluginHostSettings.cpp
        ../UniqueLibs/qtPluginHostSettings.hpp
        ../UniqueLibs/qtPluginManagementPage.cpp
        ../UniqueLibs/qtPluginManagementPage.hpp
        ../UniqueLibs/tcPluginPackage.hpp
        ../pluginHost/pluginApplicationRule.hpp
        ../commonLibs/operations/jobScheduler.cpp
        ../commonLibs/operations/jobScheduler.hpp
        ../commonLibs/operations/fileOperation.cpp
        ../commonLibs/operations/fileOperation.hpp
        ../commonLibs/storage/writableStorage.hpp
        ../UniqueLibs/nativeWritableStorage.cpp
        ../UniqueLibs/nativeWritableStorage.hpp
        ../UniqueLibs/nativeMaterializer.cpp
        ../UniqueLibs/nativeMaterializer.hpp
        ../UniqueLibs/wcxStorage.cpp
        ../UniqueLibs/wcxStorage.hpp
        ../UniqueLibs/wcxMutation.cpp
        ../UniqueLibs/wcxMutation.hpp
        ../commonLibs/storage/archiveMutation.hpp
        ../commonLibs/operations/archiveOperation.cpp
        ../commonLibs/operations/moveOperation.cpp
        ../commonLibs/operations/moveOperation.hpp
        ../commonLibs/operations/archiveOperation.hpp
        ../commonLibs/storage/materializedContent.hpp
        ../commonLibs/commands/commandBus.hpp
        ../UniqueLibs/quickVideo.cpp
        ../UniqueLibs/quickVideo.hpp
        ../UniqueLibs/commandWindow.cpp
        ../UniqueLibs/commandWindow.hpp
        ../UniqueLibs/commandUiBridge.cpp
        ../UniqueLibs/commandUiBridge.hpp
        ../UniqueLibs/fileContextMenu.cpp
        ../UniqueLibs/fileContextMenu.hpp
        ../UniqueLibs/fileContextProbes.hpp
        ../UniqueLibs/nativeFileElevation.cpp
        ../UniqueLibs/nativeFileElevation.hpp
        ../UniqueLibs/media/mediaDialog.cpp
        ../UniqueLibs/media/mediaJob.cpp
        ../UniqueLibs/jobs/fileJobService.cpp
        ../UniqueLibs/tag/tagDetailView.cpp
        ../UniqueLibs/tag/tagDetailView.hpp
        ../UniqueLibs/tag/quickTagPopup.cpp
        ../UniqueLibs/tag/quickTagPopup.hpp
        ../UniqueLibs/tag/tagCommands.cpp
        ../UniqueLibs/tag/tagCommands.hpp
        ../UniqueLibs/tag/tagTransformDialog.cpp
        ../UniqueLibs/tag/tagTransformDialog.hpp
        ../UniqueLibs/tag/tagSettingsPage.cpp
        ../UniqueLibs/tag/tagSettingsPage.hpp
        ../UniqueLibs/meta/tagCredentials.cpp
        ../UniqueLibs/meta/tagCredentials.hpp
        ../UniqueLibs/tag/tagView.cpp
        ../UniqueLibs/tag/tagView.hpp
        ../UniqueLibs/tag/tagGridModel.cpp
        ../UniqueLibs/tag/tagGridModel.hpp
        ../UniqueLibs/tag/tagForm.cpp
        ../UniqueLibs/tag/tagForm.hpp
        ../UniqueLibs/comic/comicBatch.cpp
        ../UniqueLibs/comic/comicBatch.hpp
        ../UniqueLibs/comic/comicBatchView.cpp
        ../UniqueLibs/comic/comicBatchView.hpp
        ../UniqueLibs/comic/comicBrowser.cpp
        ../UniqueLibs/comic/comicBrowser.hpp
        ../UniqueLibs/comic/comicFinder.cpp
        ../UniqueLibs/comic/comicFinder.hpp
        ../UniqueLibs/comic/comicFound.cpp
        ../UniqueLibs/comic/comicFound.hpp
        ../UniqueLibs/comic/comicLookup.cpp
        ../UniqueLibs/comic/comicLookup.hpp
        ../UniqueLibs/comic/comicMatch.cpp
        ../UniqueLibs/comic/comicMatch.hpp
        ../UniqueLibs/comic/comicRidi.cpp
        ../UniqueLibs/comic/comicRidi.hpp
        ../UniqueLibs/document/markdownProcessView.cpp
        ../UniqueLibs/document/markdownProcessView.hpp
        ../UniqueLibs/comic/comicInfo.cpp
        ../UniqueLibs/comic/comicInfo.hpp
        ../UniqueLibs/comic/comicCommands.hpp
        ../UniqueLibs/recycle/recycleBin.cpp
        ../UniqueLibs/recycle/recycleBin.hpp
        ../UniqueLibs/recycle/recycleColumns.hpp
        ../UniqueLibs/recycle/recycleCommands.hpp
        ../UniqueLibs/recycle/recycleUi.cpp
        ../UniqueLibs/recycle/recycleUi.hpp
        ../UniqueLibs/recycle/recycleView.cpp
        ../UniqueLibs/recycle/recycleView.hpp
        ../UniqueLibs/recycle/recycleProvider.cpp
        ../UniqueLibs/recycle/recycleProvider.hpp
        ../UniqueLibs/comic/comicCover.cpp
        ../UniqueLibs/comic/comicCover.hpp
        ../UniqueLibs/comic/comicDetailView.cpp
        ../UniqueLibs/comic/comicDetailView.hpp
        ../UniqueLibs/comic/comicFields.cpp
        ../UniqueLibs/comic/comicFields.hpp
        ../UniqueLibs/comic/comicForm.cpp
        ../UniqueLibs/comic/comicForm.hpp
        ../UniqueLibs/comic/comicPages.cpp
        ../UniqueLibs/comic/comicPages.hpp
        ../UniqueLibs/comic/comicPanes.cpp
        ../UniqueLibs/comic/comicPanes.hpp
        ../UniqueLibs/comic/comicPopup.cpp
        ../UniqueLibs/comic/comicPopup.hpp
        ../UniqueLibs/comic/comicProbe.cpp
        ../UniqueLibs/comic/comicProbe.hpp
        ../UniqueLibs/comic/comicSession.cpp
        ../UniqueLibs/comic/comicSession.hpp
        ../UniqueLibs/comic/comicSettings.cpp
        ../UniqueLibs/comic/comicSettingsPage.cpp
        ../UniqueLibs/comic/comicSettingsPage.hpp
        ../UniqueLibs/comic/comicSettings.hpp
        ../UniqueLibs/comic/comicSettingsFile.cpp
        ../UniqueLibs/comic/comicUi.cpp
        ../UniqueLibs/comic/comicTable.hpp
        ../UniqueLibs/comic/comicTabs.cpp
        ../UniqueLibs/comic/comicTabs.hpp
        ../UniqueLibs/comic/comicUi.hpp
        ../UniqueLibs/listingRows.hpp
        ../UniqueLibs/comic/comicName.cpp
        ../UniqueLibs/comic/comicName.hpp
        ../UniqueLibs/comic/comicStore.cpp
        ../UniqueLibs/comic/comicStore.hpp
        ../UniqueLibs/comic/comicJob.cpp
        ../UniqueLibs/comic/comicJob.hpp
        ../UniqueLibs/meta/safeTagWriter.cpp
        ../UniqueLibs/meta/companionJob.cpp
        ../UniqueLibs/meta/companionPlanner.cpp
        ../UniqueLibs/meta/companionDialog.cpp
        ../UniqueLibs/commandUiBridgePeer.cpp
        ../UniqueLibs/remote/pcNames.cpp
        ../UniqueLibs/remote/peerCommands.cpp
        ../UniqueLibs/remote/peerCommands.hpp
        ../UniqueLibs/remote/peerDrives.hpp
        ../UniqueLibs/remote/peerJobs.cpp
        ../UniqueLibs/remote/peerJobs.hpp
        ../UniqueLibs/remote/peerWatch.cpp
        ../UniqueLibs/remote/peerWatch.hpp
        ../UniqueLibs/fileJobUi.cpp
        ../UniqueLibs/fileJobInteraction.cpp
        ../UniqueLibs/fileJobInteraction.hpp
        UIs/fileAttributesDialog.cpp
        UIs/fileAttributesDialog.hpp
        ../UniqueLibs/fileAttributes.hpp
        ../UniqueLibs/fileJobUi.hpp
        ../UniqueLibs/jobProgressText.hpp
        ../UniqueLibs/jobProgressRow.hpp
        ../commonLibs/columns/columnContracts.hpp
        ../commonLibs/columns/builtInColumns.hpp
        ../commonLibs/columns/columnProfileStorage.hpp
        ../commonLibs/view/columnWidthCodec.hpp
        ../commonLibs/view/columnWidthPolicy.hpp
        ../UniqueLibs/settings/appSettings.hpp
        ../UniqueLibs/columnWidthSettings.hpp
        ../UniqueLibs/qtitanColumnAdapter.hpp
        ../UniqueLibs/qtitanGrouping.hpp
        ../UniqueLibs/qtitanColumnAlignment.hpp
        ../UniqueLibs/columnAutoSelection.hpp
        ../UniqueLibs/qtColumnProfileEditor.cpp
        ../UniqueLibs/qtColumnProfileEditor.hpp
        ../UniqueLibs/qtFlatProfileEditor.cpp
        ../UniqueLibs/qtFlatProfileEditor.hpp
        ../commonLibs/columns/flatProfile.hpp
        ../commonLibs/columns/wideProfile.hpp
        ../UniqueLibs/qtitanColumnAdapter.cpp
        ../commonLibs/storage/storage.hpp
        ../UniqueLibs/storageProviders.cpp
        ../UniqueLibs/storageProviders.hpp
        ../UniqueLibs/backgroundJobMgr.cpp
        ../UniqueLibs/backgroundJobMgr.hpp
        ../UniqueLibs/builtInFsModel.cpp
        ../UniqueLibs/builtInFsModel.hpp
        ../UniqueLibs/everythingSearchSession.hpp
        ../UniqueLibs/flatListingSession.hpp
        ../commonLibs/columns/sortRankWorker.hpp
        ../UniqueLibs/builtInVolumeModel.cpp
        ../UniqueLibs/builtInVolumeModel.hpp
        ../UniqueLibs/cmnHCModelUtils.cpp
        ../UniqueLibs/cmnHCModelUtils.hpp
        ../UniqueLibs/cmnHCUtils.cpp
        ../UniqueLibs/shellContextMenu.cpp
        ../UniqueLibs/cmnHCUtils.hpp
        ../UniqueLibs/cmnTypeDefs.hpp
        ../UniqueLibs/cmnTypeDefs_Name.hpp
        ../UniqueLibs/cmnTypeDefs_Opts.cpp
        ../UniqueLibs/cmnTypeDefs_Opts.hpp
        ../UniqueLibs/colorSchemeMgr.cpp
        ../UniqueLibs/colorSchemeMgr.hpp
        ../UniqueLibs/column_Defs.hpp
        ../UniqueLibs/columnMgr.cpp
        ../UniqueLibs/columnMgr.hpp
        ../UniqueLibs/commandMgr.cpp
        ../UniqueLibs/commandMgr.hpp
        ../UniqueLibs/commandMgr_Defs.hpp
        ../UniqueLibs/externalEditorMgr.cpp
        ../UniqueLibs/externalEditorMgr.hpp
        ../UniqueLibs/globalCtx.hpp
        ../UniqueLibs/model_defs.cpp
        ../UniqueLibs/model_defs.hpp
        ../UniqueLibs/fileIconService.cpp
        ../UniqueLibs/fileIconService.hpp
        ../UniqueLibs/nativeIconExtractor.cpp
        ../UniqueLibs/nativeIconExtractor.hpp
        ../UniqueLibs/pixmapCacheEx.cpp
        ../UniqueLibs/pixmapCacheEx.hpp
        ../UniqueLibs/SHChangeNotify.cpp
        ../UniqueLibs/SHChangeNotify.hpp
        ../UniqueLibs/solAdminWIthIPC.hpp
        ../UniqueLibs/solFavoriteDirMgr.cpp
        ../UniqueLibs/solFavoriteDirMgr.hpp
        ../UniqueLibs/shellFolderToken.cpp
        ../UniqueLibs/shellFolderToken.hpp
        ../UniqueLibs/inputGate.cpp
        ../UniqueLibs/inputGate.hpp
        ../UniqueLibs/solMultiLang_Defs.hpp
        ../UniqueLibs/solTCPluginMgr.cpp
        ../UniqueLibs/solTCPluginMgr.hpp
        ../UniqueLibs/audio/loudness.hpp
        ../UniqueLibs/audio/loudnessMeter.cpp
        ../UniqueLibs/audio/loudnessMeter.hpp
        ../UniqueLibs/audio/loudnessStore.cpp
        ../UniqueLibs/audio/loudnessStore.hpp
        ../UniqueLibs/audio/audioQueue.hpp
        ../UniqueLibs/audio/audioEngine.cpp
        ../UniqueLibs/audio/audioEngine.hpp
        ../UniqueLibs/video/videoCommands.hpp
        ../UniqueLibs/video/videoFormats.hpp
        ../UniqueLibs/audio/audioSession.cpp
        ../UniqueLibs/audio/audioSession.hpp
        ../UniqueLibs/system/systemSupport.cpp
        ../UniqueLibs/system/systemSupport.hpp
        ../UniqueLibs/system/processModel.cpp
        ../UniqueLibs/system/processModel.hpp
        ../UniqueLibs/system/serviceModel.cpp
        ../UniqueLibs/system/serviceModel.hpp
        ../UniqueLibs/system/systemCommands.cpp
        ../UniqueLibs/system/systemCommands.hpp
        ../UniqueLibs/commandRegistryTransfer.cpp
        ../UniqueLibs/registry/registryTransferCommands.cpp
        ../UniqueLibs/registry/registryCommands.cpp
        ../UniqueLibs/registry/registryCommands.hpp
)
qt_add_executable(HyperCommander
        ${PROJECT_SOURCES}
        ${COMMONLIBS_SRC} ${EXTERNAL_SRC}
        ${PROJECT_MODULE_SRC}
        ${PROJECT_UI_SRC}
        ${UNIQUELIBS_SRC}
)
hc_add_version_resource(HyperCommander "HyperCommander" ICON "${CMAKE_CURRENT_SOURCE_DIR}/Resources/HyperCommander.ico")
include("${PROJECT_SOURCE_DIR}/cmake/BundledFonts.cmake")
hc_add_bundled_fonts(HyperCommander)

target_precompile_headers( HyperCommander PRIVATE stdafx.h )
target_link_libraries(HyperCommander PRIVATE hc_workspace_ui)
# 메인 프로그램도 표지 작업자가 쓰는 PDFium 잠금을 공유한다. 통합 시험에서는 문서 모듈이 이미 제공한다.
target_sources(HyperCommander PRIVATE ../HyperEditor/src/pdf/PDFRenderSession.cpp)
set_source_files_properties(../HyperEditor/src/pdf/PDFRenderSession.cpp PROPERTIES
    SKIP_PRECOMPILE_HEADERS ON INCLUDE_DIRECTORIES "${PROJECT_SOURCE_DIR}/HyperEditor/src;${HC_PDFIUM_ROOT}/include")
hc_deploy_document_engine(HyperCommander)
include("${PROJECT_SOURCE_DIR}/cmake/ScriptEditor.cmake")
target_link_libraries(HyperCommander PRIVATE hc_script_editor_core hc_peer_receiver hc_peer_ui hc_peer_index hc_peer_archive
    hc_peer_view hc_peer_edit hc_peer_compare hc_conpty hc_admin_runtime)

include("${PROJECT_SOURCE_DIR}/cmake/MediaConverter.cmake")
qt_add_library(hc_tag_fingerprint STATIC ../UniqueLibs/tag/online/fingerprint.cpp)
target_include_directories(hc_tag_fingerprint PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs" "${PROJECT_SOURCE_DIR}/HyperCommanderAdmin")
target_precompile_headers(hc_tag_fingerprint PRIVATE stdafx.h)
target_compile_options(hc_tag_fingerprint PRIVATE /utf-8)
target_link_libraries(hc_tag_fingerprint PRIVATE Qt6::Widgets hc_tag_heif hc_update_core hc_media_converter hc_media_ffmpeg)
add_dependencies(hc_tag_fingerprint hc_tag_package)
target_include_directories(hc_tag_fingerprint PRIVATE "${CMAKE_BINARY_DIR}/HyperCommanderBuiltInPlugin/HyperTag/$<CONFIG>")
target_compile_definitions(hc_tag_fingerprint PRIVATE HC_VERIFY_CHROMAPRINT_SIGNATURE=$<AND:$<BOOL:${HC_PRODUCT_SIGNING}>,$<CONFIG:Release>>)
if(HC_TAG_TMDB)
    set_source_files_properties("${HC_TAG_TMDB_LOGO}" PROPERTIES QT_RESOURCE_ALIAS "tmdb-logo")
    qt_add_resources(HyperCommander tmdb_credit PREFIX "/tag" FILES "${HC_TAG_TMDB_LOGO}")
endif()
add_subdirectory("${PROJECT_SOURCE_DIR}/externalLibs/libebur128" "${CMAKE_CURRENT_BINARY_DIR}/libebur128")
target_link_libraries(HyperCommander PRIVATE hc_startup_fonts hc_media_converter hc_tag_fingerprint hc_media_ffmpeg hc_ebur128 hc_video_ui hc_video_service)

# Export the actual target inputs so the legacy VS project can be checked for drift.
set(HC_SOURCE_INVENTORY "")
set(HC_PROJECT_INVENTORY "")
foreach(HC_INVENTORY_TARGET IN ITEMS HyperCommander hc_system hc_archive_creation hc_passwords hc_script_runtime hc_builtin_iso hc_builtin_sevenzip hc_builtin_unegg hc_viewer_core hc_viewer_qt hc_plugin_viewer_qt hc_plugin_viewer_sessions hc_wcx_backend hc_plugin_contract hc_plugin_manifest hc_plugin_process hc_update_core hc_update_qt)
    get_target_property(HC_SOURCE_INPUTS ${HC_INVENTORY_TARGET} SOURCES)
    get_target_property(HC_SOURCE_DIRECTORY ${HC_INVENTORY_TARGET} SOURCE_DIR)
    get_target_property(HC_TARGET_BINARY_DIRECTORY ${HC_INVENTORY_TARGET} BINARY_DIR)
    string(APPEND HC_PROJECT_INVENTORY "${HC_TARGET_BINARY_DIRECTORY}/${HC_INVENTORY_TARGET}.vcxproj\n")
    foreach(HC_SOURCE IN LISTS HC_SOURCE_INPUTS)
        if(NOT HC_SOURCE MATCHES "\\$<")
            cmake_path(ABSOLUTE_PATH HC_SOURCE BASE_DIRECTORY "${HC_SOURCE_DIRECTORY}" NORMALIZE OUTPUT_VARIABLE HC_SOURCE_ABSOLUTE)
            string(APPEND HC_SOURCE_INVENTORY "${HC_SOURCE_ABSOLUTE}\n")
        endif()
    endforeach()
endforeach()
file(WRITE "${CMAKE_BINARY_DIR}/hc-product-sources.txt" "${HC_SOURCE_INVENTORY}")
file(WRITE "${CMAKE_BINARY_DIR}/hc-product-projects.txt" "${HC_PROJECT_INVENTORY}")

target_include_directories(HyperCommander PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/UniqueLibs
)

target_compile_options(HyperCommander PRIVATE
        $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>
        $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/bigobj>
)

set_target_properties(HyperCommander
        PROPERTIES
        WIN32_EXECUTABLE TRUE
)

target_link_libraries(HyperCommander
        PRIVATE
        hc_script_runtime
        hc_git_ui hc_git hc_books_ui
        hc_remote_ui hc_remote_shell hc_remote_client
        hc_terminal_view
        hc_registry_models
        hc_registry_editors
        hc_environment_editors
        Qtitan::Grid
        Fm::style
        Fm::widgets
        Fm::filelist
        Qt::Core
        Qt::Concurrent
        Qt::Gui
        Qt::Sql
        Qt::Network
        Qt::UiTools
        Qt::PrintSupport
        Qt::Widgets
        Qt::Multimedia
        Qt6::CorePrivate
        Qt6::GuiPrivate
        Qt6::WidgetsPrivate
        hc_viewer_qt hc_document_open
        hc_image_upscale_runtime
        hc_file_locks
        hc_wcx_backend
        hc_plugin_process
        hc_builtin_iso
        hc_archive_creation
        hc_passwords
        hc_builtin_sevenzip hc_builtin_unegg hc_tag_fields hc_tag_heif crypt32 hc_update_qt
)

# Keep the application executable immediately runnable from its build directory.
add_custom_command(TARGET HyperCommander POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:HyperCommander>/Licenses/libebur128"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${PROJECT_SOURCE_DIR}/externalLibs/libebur128/COPYING" "${PROJECT_SOURCE_DIR}/externalLibs/libebur128/queue/sys/queue.h"
        "$<TARGET_FILE_DIR:HyperCommander>/Licenses/libebur128/"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:HyperCommander>/Licenses/Lua"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${PROJECT_SOURCE_DIR}/commonLibs/scripting/ThirdPartyNotices.txt"
        "$<TARGET_FILE_DIR:HyperCommander>/Licenses/Lua/ThirdPartyNotices.txt"
    VERBATIM)
hc_enable_qt_deployment(HyperCommander PLUGINS)
add_dependencies(HyperCommander hc_tag_translation)
add_dependencies(HyperCommander hc-plugin-host-x64 hc_hyperviewer_package HyperCommanderUpdater)
# The site of the comic lookup is shown by the preview helper.
if(TARGET hc-rst-preview)
    add_dependencies(HyperCommander hc-rst-preview)
endif()

# Opt-in live integration tests compile the same UI/model sources with a test entry
# point. They must never run implicitly on developer or CI machines without a NAS.
option(HC_BUILD_SMB_TESTS "Build the live SMB application integration tests" OFF)
if(BUILD_TESTING AND HC_BUILD_SMB_TESTS)
    find_package(Qt6 6.12 REQUIRED COMPONENTS Test)
    qt_add_library(hc_wcx_fixture SHARED ../tests/wcxFixture.cpp)
    target_include_directories(hc_wcx_fixture PRIVATE ${PROJECT_SOURCE_DIR})
    target_compile_options(hc_wcx_fixture PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
    set_target_properties(hc_wcx_fixture PROPERTIES SUFFIX ".wcx64")
    set(HC_SMB_SOURCES ${PROJECT_SOURCES})
    list(REMOVE_ITEM HC_SMB_SOURCES main.cpp)
    # 책 화면 시험은 HyperViewer와 같은 문서 위젯을 쓴다. 편집기와 마크다운의 QObject를 두 번 링크하지 않는다.
    set(HC_SMB_LIB_SOURCES ${UNIQUELIBS_SRC})
    list(FILTER HC_SMB_LIB_SOURCES EXCLUDE REGEX "markdownProcessView[.](cpp|hpp)$")
    qt_add_library(hc_book_test_script STATIC
        "${HC_SCRIPT_DIR}/scriptEditor.cpp" "${HC_SCRIPT_DIR}/scriptEditor.hpp"
        "${HC_SCRIPT_DIR}/luaLanguageService.cpp" "${HC_SCRIPT_DIR}/luaLanguageService.hpp")
    target_include_directories(hc_book_test_script PRIVATE "${PROJECT_SOURCE_DIR}/HyperEditor"
        "${HC_EDIT_ROOT}" "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/commonLibs")
    target_link_libraries(hc_book_test_script PRIVATE hc_script_runtime hc_scintilla hc_lexilla
        hc_document_completion hc_hypereditor Fm::widgets Qt6::Widgets Qt6::Concurrent)
    target_compile_options(hc_book_test_script PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>)
    target_compile_definitions(hc_book_test_script PRIVATE MV_DIRECT_SCINTILLA_HAS_LEXILLA_LEXERS=1)
    qt_add_executable(hc_smb_tests
        ../tests/tstSmb.cpp
        ../tests/books/tstBookIntegration.cpp
        ../tests/books/desktop/tstBookDesktop.cpp
        ../tests/git/gitFixture.cpp
        ../tests/driveProbeFixture.hpp
        ${HC_SMB_SOURCES}
        ${COMMONLIBS_SRC} ${EXTERNAL_SRC}
        ${PROJECT_MODULE_SRC} ${PROJECT_UI_SRC} ${HC_SMB_LIB_SOURCES}
    )
    target_precompile_headers(hc_smb_tests PRIVATE stdafx.h)
    if(HC_TAG_TMDB)
        qt_add_resources(hc_smb_tests tmdb_credit_test PREFIX "/tag" FILES "${HC_TAG_TMDB_LOGO}")
    endif()
    target_include_directories(hc_smb_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/UniqueLibs)
    target_compile_options(hc_smb_tests PRIVATE
        $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/utf-8>
        $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/bigobj>
    )
    get_target_property(HC_PRODUCT_LIBRARIES HyperCommander LINK_LIBRARIES)
    if(TARGET hc_remote_fixture_client)
        list(REMOVE_ITEM HC_PRODUCT_LIBRARIES hc_remote_client)
        list(APPEND HC_PRODUCT_LIBRARIES hc_remote_fixture_client)
        if(NOT HC_PRODUCT_SIGNING)
            target_compile_definitions(hc_remote_fixture_client PRIVATE HC_VIDEO_FIXTURE=1)
        endif()
        add_dependencies(hc_smb_tests hc_remote_test_host hc_remote_loopback)
        # The panel tests start the receiving PC from this executable.
        if(TARGET hc_remote_10b_tests)
            add_dependencies(hc_smb_tests hc_remote_10b_tests)
        endif()
    endif()
    list(REMOVE_ITEM HC_PRODUCT_LIBRARIES hc_script_editor_core)
    target_link_libraries(hc_smb_tests PRIVATE hc_book_test_script ${HC_PRODUCT_LIBRARIES} Qt6::Test hc_tag_fingerprint hc_document_widgets)
    # Invoke-LocalUiTests는 테스트 종류에 관계없이 인덱서와 두 비교 실행 파일을 복사한다.
    add_dependencies(hc_smb_tests hc_tag_translation hc_wcx_fixture hc-plugin-host-x64 hc-indexd HyperCompare HyperCompareCli)
    hc_enable_qt_deployment(hc_smb_tests TEST PLUGINS)
endif()

add_custom_command(TARGET HyperCommander POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "$<TARGET_FILE_DIR:HyperCommander>/Licenses/waterColorStyle"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${PROJECT_SOURCE_DIR}/externalLibs/waterColorStyle/LICENSE"
        "$<TARGET_FILE_DIR:HyperCommander>/Licenses/waterColorStyle/LICENSE"
    VERBATIM)
