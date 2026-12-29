# Explicit production sources grouped by domain; the root owns target creation.
target_sources(${PROJECT_NAME} PRIVATE
    # Analysis
    analysis/internal/FeatureAnalysis.h
    analysis/internal/FeatureAnalysis.cpp
    analysis/AnalysisTypes.h
    analysis/internal/AnalysisWorkingData.h
    analysis/internal/BeatAnalysis.h
    analysis/internal/BeatAnalysis.cpp
    analysis/AnalysisOptions.h
    analysis/internal/ElectronicAnalysis.h
    analysis/internal/ElectronicAnalysis.cpp
    analysis/internal/AnalysisOrchestrator.h
    analysis/internal/AnalysisOrchestrator.cpp
    analysis/internal/StructureFusion.cpp
    analysis/internal/VocalActivity.cpp

    # Application
    app/ApplicationBootstrap.cpp
    app/CiSmokeTest.cpp
    app/ApplicationLifecycle.cpp
    requests/SongMatcher.h
    requests/SongRequestMatching.h
    requests/SongMatcher.cpp
    requests/SongRequestStore.h
    requests/SongRequestStore.cpp
    requests/SongRequestEndpoint.h
    requests/SongRequestEndpoint.cpp
    requests/SongRequestServer.h
    requests/SongRequestServer.cpp
    requests/SongRequestController.h
    requests/SongRequestController.cpp
    app/DualScreenController.h
    app/DualScreenController.cpp
    app/TerminalUi.h
    app/TerminalUi.cpp
    app/ControlClock.cpp
    app/RenderPressurePolicy.h
    app/RenderPressurePolicy.cpp
    app/UiPreferences.h
    app/MixerControl.h
    app/MixerControl.cpp
    app/LoudnessMonitor.cpp
    app/AutomixController.h
    app/AutomixController.cpp
    app/MidiClockController.h
    app/MidiClockController.cpp
    controllers/midi/MidiClockScheduler.h
    app/MixTracklistController.h
    app/MixTracklistController.cpp
    audio/MixTracklist.h
    deck/PhraseCounter.h
    deck/KeySync.h
    analysis/SongStructure.h
    analysis/SongParts.h
    deck/automix/AutomixPlanner.h
    deck/automix/AutomixPlanner.cpp
    app/LoudnessMonitor.h
    audio/LoudnessMeter.h
    app/LsanSuppressions.cpp
    app/CursorControl.h
    app/SettingsManager.h
    app/SettingsManager.cpp

    # Stems
    stems/StemTrackData.h
    stems/StemMixState.h
    stems/StemChunkPlan.h
    stems/StemInference.h
    stems/StemInference.cpp
    stems/StemSeparationService.h
    stems/StemSeparationService.cpp
    stems/StemsController.h
    stems/StemsController.cpp

    # Audio
    audio/device/AudioDeviceService.h
    audio/device/AudioDeviceService.cpp
    audio/cache/AudioCacheTypes.h
    audio/cache/AudioPageCache.h
    audio/cache/AudioPageCache.cpp
    audio/cache/CachedPlaybackAudioSource.h
    audio/cache/CachedPlaybackAudioSource.cpp
    audio/DeckAudioPipeline.cpp
    audio/device/AudioDeviceUtils.cpp
    audio/AudioEngine.h
    audio/AudioEngine.cpp
    audio/SetRecorder.cpp
    audio/SetRecorder.h
    audio/SamplerAudioEngine.cpp
    audio/SamplerAudioEngine.h
    audio/SamplerController.cpp
    app/RmxController.cpp
    audio/SamplerEditor.cpp
    audio/SamplerController.h
    audio/SamplerMidiPickup.h
    audio/AudioBusMixer.h
    audio/AudioBusMixer.cpp
    audio/TimeStretchProcessor.cpp
    audio/DeckChannelProcessor.cpp
    audio/internal/BrickwallLimiter.h
    audio/internal/BrickwallLimiter.cpp
    audio/internal/HermiteResamplingAudioSource.h
    audio/internal/HermiteResamplingAudioSource.cpp
    audio/internal/ScratchResampler.h
    audio/internal/ScratchResampler.cpp
    audio/RenderModeRouter.h
    audio/RenderModeRouter.cpp

    # Controllers
    controllers/ControllerIntegrationManager.h
    controllers/ControllerIntegrationManager.cpp
    controllers/midi/ParameterStore.h
    controllers/midi/AlsaMidiTransport.h
    controllers/midi/AlsaMidiTransport.cpp
    controllers/midi/MidiFeedbackController.h
    controllers/midi/MidiFeedbackController.cpp
    controllers/midi/LevelMeterBallistics.h
    controllers/midi/MidiInputState.h
    controllers/midi/MidiControllerManager.h
    controllers/midi/MidiParameterDispatch.h
    controllers/midi/MidiControllerManager.cpp
    controllers/midi/MidiDeviceEnumeration.cpp
    controllers/midi/MidiMappingLoader.cpp
    controllers/midi/MidiParameterDispatch.cpp
    controllers/flx10/Flx10WaveformRefresh.h
    controllers/flx10/Flx10ControllerIdentity.h
    controllers/flx10/DDJFLX10Controller.h
    controllers/flx10/DDJFLX10Controller.cpp
    controllers/flx10/Flx10HidTransport.cpp
    controllers/flx10/Flx10HidSupport.h
    controllers/flx10/Flx10ConnectionPolicy.h
    controllers/flx10/Flx10HidReport.h
    controllers/flx10/Flx10MacHidTransport.h
    controllers/flx10/Flx10Display.cpp
    controllers/flx10/Flx10MidiBridge.cpp
    controllers/flx10/Flx10BeatFxDisplay.h
    controllers/flx10/Flx10BeatFxDisplay.cpp
    controllers/flx10/Flx10BeatFxIntegration.cpp
    controllers/flx10/Flx10InputOwnershipBridge.cpp

    # Decks
    deck/DjEngine.h
    deck/DjEngine.cpp
    deck/DjEngineStems.cpp
    deck/DjEngineTransport.cpp
    deck/DjEngineCues.cpp
    deck/DjEnginePerformance.cpp
    deck/DeckCueLoopController.cpp
    deck/DeckCueLoopController.h
    deck/DeckTrackLoader.cpp
    deck/DeckTrackLoader.h
    deck/DeckTransport.cpp
    deck/DeckTransport.h
    deck/sync/DeckSync.cpp
    deck/sync/DeckSync.h
    deck/scratch/ScratchSession.h
    deck/scratch/ScratchSession.cpp
    deck/scratch/ScratchController.h
    deck/scratch/ScratchController.cpp
    deck/scratch/ScratchInput.h

    # Domain values
    domain/TrackData.h
    domain/TrackData.cpp
    domain/DomainTypes.h

    # Effects
    fx/FxTypes.h
    fx/FxPrimitives.h
    fx/FxManager.h
    fx/FxManager.cpp
    fx/FxProcessor.h
    fx/FxProcessor.cpp

    # Library and device sources
    library/MediaIoScheduler.h
    library/MediaIoScheduler.cpp
    library/LibraryManager.h
    library/LibraryManager.cpp
    library/CoverArtExtractor.h
    library/CoverArtExtractor.cpp
    library/LibraryCoverService.h
    library/LibraryCoverService.cpp
    library/LibraryPreviewPlayer.h
    library/LibraryPreviewPlayer.cpp
    library/LibraryDatabase.h
    library/LibraryDatabase.cpp
    library/LibraryPersistence.cpp
    library/persistence/DatabaseWorker.h
    library/persistence/DatabaseWorker.cpp
    library/LibraryAnalysisManager.h
    library/LibraryAnalysisManager.cpp
    library/LibraryTableModel.h
    library/LibraryTableModel.cpp
    library/LibrarySearchQuery.h
    library/LibrarySearchQuery.cpp
    library/TrackMetadataEdit.cpp
    library/FolderSyncPlan.cpp
    library/LibraryFolderSync.cpp
    library/LibraryPlaylistFiles.cpp
    library/LibraryHealth.cpp
    library/CollectionHealth.h
    library/CollectionHealth.cpp
    library/LibraryRekordboxImport.cpp
    library/LibraryRbUsbExport.cpp
    library/usb/RekordboxUsbWriter.cpp
    library/usb/RekordboxUsbAnalysis.cpp
    library/usb/RekordboxUsbModern.cpp
    library/usb/RekordboxUsbPdb.cpp
    library/RekordboxUsbImport.cpp
    library/RekordboxXml.h
    library/RekordboxXml.cpp
    library/PlaylistFiles.h
    library/PlaylistFiles.cpp
    library/TrackIdentity.h
    library/devices/DeviceLibraryManager.h
    library/devices/DeviceLibraryManager.cpp
    library/devices/rekordbox/RekordboxTypes.h
    library/devices/rekordbox/RekordboxPdbReader.cpp
    library/devices/rekordbox/RekordboxAnalysisReader.cpp
    library/devices/rekordbox/RekordboxAnalysisWriter.cpp
    library/devices/rekordbox/RekordboxLibraryBpmWriter.cpp
    library/devices/rekordbox/RekordboxDeviceSource.h
    library/devices/rekordbox/RekordboxDeviceSource.cpp
    library/devices/rekordbox/LocalRbDatabase.cpp

    # Link and platform adapters
    app/DjNetwork.h
    link/DjNetwork.cpp
    link/StageState.cpp
    link/StageState.h
    link/DjLinkProtocol.h
    link/DjLinkProtocol.cpp
    link/LinkSource.h
    link/LinkSource.cpp
    link/LinkCatalog.cpp
    link/LinkCatalog.h
    link/LinkManager.h
    link/LinkManager.cpp
    platform/AudioThreadScheduling.h
    platform/AudioThreadScheduling.cpp
    platform/FileManagerLaunch.h
    platform/PosixSignalHandler.h
    platform/PosixSignalHandler.cpp
    platform/SystemMonitor.h
    platform/SystemMonitor.cpp

    # Waveform analysis and rendering
    waveform/WaveformTypes.h
    waveform/WaveformLineBuilder.h
    waveform/WaveformVisualStyle.h
    waveform/WaveformAggregator.h
    waveform/WaveformAggregator.cpp
    waveform/WaveformLineStore.cpp
    waveform/WaveformAnalyzer.h
    waveform/WaveformAnalyzer.cpp
    waveform/WaveformCache.h
    waveform/WaveformCache.cpp
    waveform/internal/WaveformEnvelopePass.h
    waveform/internal/WaveformEnvelopePass.cpp
    waveform/render/OverviewWaveformItem.h
    waveform/render/OverviewWaveformItem.cpp
    link/brock/BrockLinkLogic.h
    link/brock/BrockLinkProtocol.h
    link/brock/BrockLinkCodec.h
    link/brock/BrockLinkSecurity.h
    link/brock/BrockLinkRemoteDeck.h
    link/brock/BrockLinkManager.h
    link/brock/BrockLinkTransfer.h
    link/brock/BrockLinkTransfer.cpp
    link/brock/BrockLinkMirror.h
    link/brock/BrockLinkMirror.cpp
    link/brock/BrockLinkManager.cpp
    link/brock/BrockLinkEngineState.h
    link/brock/BrockLinkEngineState.cpp
    waveform/render/BeatStripItem.h
    waveform/render/BeatStripItem.cpp
    waveform/render/LinkWaveformItem.h
    waveform/render/LinkWaveformItem.cpp
    waveform/render/ScrollingWaveformItem.h
    waveform/render/ScrollingWaveformItem.cpp
    waveform/render/StemWaveformAnimator.h
    waveform/render/StemWaveformTextureNode.h
    waveform/render/StemWaveformTextureNode.cpp
    waveform/render/WaveformRenderMath.h
    waveform/render/WaveformTileRasterizer.h
    waveform/render/WaveformTileRasterizer.cpp
)

# Preserve the public QRC path despite the centralized manifest's source scope.
set_source_files_properties(controllers/mappings/DDJ-FLX10.brockdj.xml PROPERTIES
    QT_RESOURCE_ALIAS "mappings/midi/DDJ-FLX10.brockdj.xml")
qt_add_resources(${PROJECT_NAME} "BrockDJ_controller_mappings"
    PREFIX "/controllers"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/controllers"
    FILES controllers/mappings/DDJ-FLX10.brockdj.xml
)

# The root owns qt_add_qml_module(); its file paths are root-relative.
set(BROCKDJ_QML_FILES
    src/qml/main.qml
    src/qml/components/UiTheme.qml
    src/qml/components/ScreenFocus.qml
    src/qml/components/ControlPalette.qml
    src/qml/components/OutsidePress.qml
    src/qml/components/ControlFrame.qml
    src/qml/components/PopupFrame.qml
    src/qml/components/MenuEntry.qml
    src/qml/components/UiMenu.qml
    src/qml/components/UiMenuSeparator.qml
    src/qml/components/SegmentedGroup.qml
    src/qml/components/UiBadge.qml
    src/qml/components/UiDialog.qml
    src/qml/components/UiScrollBar.qml
    src/qml/components/UiSpinBox.qml
    src/qml/components/UiProgress.qml
    src/qml/components/UiIcon.qml
    src/qml/components/StatusDot.qml
    src/qml/components/UiCheckBox.qml
    src/qml/components/UiRadioButton.qml
    src/qml/components/UiSwitch.qml
    src/qml/components/TextInputField.qml
    src/qml/components/Knob.qml
    src/qml/components/Button.qml
    src/qml/components/IconButton.qml
    src/qml/components/NavigationTile.qml
    src/qml/components/Slider.qml
    src/qml/components/ComboBox.qml
    src/qml/deck/DeckControl.qml
    src/qml/deck/DeckTrackInfoPanel.qml
    src/qml/waveform/EnlargedWaveform.qml
    src/qml/mixer/MixerSection.qml
    src/qml/mixer/FxBar.qml
    src/qml/performance/PerformanceWorkspace.qml
    src/qml/performance/PerformanceWaveformScreen.qml
    src/qml/performance/PerformanceBackdrop.qml
    src/qml/performance/PerformancePads.qml
    src/qml/performance/PartKnobs.qml
    src/qml/performance/SamplerPanel.qml
    src/qml/performance/SamplerEditor.qml
    src/qml/performance/EffectsPage.qml
    src/qml/performance/RmxPanel.qml
    src/qml/performance/RmxStation.qml
    src/qml/library/Library.qml
    src/qml/library/DjNetworkPage.qml
    src/qml/library/LinkDeckStrip.qml
    src/qml/library/LibraryWorkspaceHeader.qml
    src/qml/library/LibraryWorkspaceDecks.qml
    src/qml/library/CompactDeckBar.qml
    src/qml/library/LibraryWorkspaceChooser.qml
    src/qml/library/LibrarySourceRail.qml
    src/qml/library/SourcePage.qml
    src/qml/library/UsbDeviceAction.qml
    src/qml/library/CollectionHealthView.qml
    src/qml/library/TrackEditorPanel.qml
    src/qml/settings/SettingsPanel.qml
    src/qml/settings/MappingEditorWindow.qml
    src/qml/shell/AppOverlays.qml
    src/qml/shell/TopHeader.qml
    src/qml/shell/SongRequestsPanel.qml
    src/qml/development/DevelopmentControlsWindow.qml
    src/qml/development/Flx10BeatFxDiagnostics.qml
    src/qml/development/ComponentGallery.qml
    PARENT_SCOPE
)
qt_add_shaders(${PROJECT_NAME} "sidebar_shaders"
    PREFIX "/shaders"
    BASE "qml/performance"
    FILES "qml/performance/sidebarblur.frag" "qml/performance/modalblur.frag"
)
qt_add_shaders(${PROJECT_NAME} "stem_waveform_shaders"
    PREFIX "/shaders"
    BASE "waveform/render"
    FILES "waveform/render/stemwaveform.vert" "waveform/render/stemwaveform.frag"
)
