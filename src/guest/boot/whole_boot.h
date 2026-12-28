#ifndef FGO_WHOLE_BOOT_H
#define FGO_WHOLE_BOOT_H
#include "runtime.h"
#include "cabinet_service.h"
#include "boot_files.h"
#include "boot_display.h"
#include "arcade_service.h"
#include "device_service.h"
#include "portable_bootstrap.h"
#include "portable_capabilities.h"
#include "portable_input.h"
#include "game_input.h"
#include "gamepad.h"
#include "local_profile.h"
#include "local_master.h"
#include "local_summon.h"
#include "local_issue.h"
#include "local_sortie.h"
#include "local_quest.h"
#include "local_play.h"
#include "local_event.h"
#include "language_pack.h"
#include "digital_deck.h"
#include "audio_output.h"
#include "executor/guest_watch.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_WHOLE_BOOT_VERSION=2,FGO_WHOLE_BOOT_REAL=1,FGO_WHOLE_BOOT_DIAGNOSTIC=2,FGO_WHOLE_BOOT_PORTABLE=3 };
/* Cabinet set-up of a standalone installation. SAVED: whatever the game's own settings file
   says (none yet: the game's default, satellite). MAIN_UNIT: when no settings file exists
   yet, one is written with the start-up mode an operator would choose for a single cabinet.
   An existing file is never touched. */
enum { FGO_WHOLE_BOOT_STARTUP_SAVED=0,FGO_WHOLE_BOOT_STARTUP_MAIN_UNIT=1 };
typedef struct fgo_whole_boot fgo_whole_boot;
typedef struct {
    uint32_t version,mode;
    fgo_runtime *runtime;
    const char *work_image_utf8,*owned_output_utf8;
    fgo_cabinet_service *cabinet;
    fgo_boot_files *files;
    fgo_boot_display *display;
    uint64_t timeout_ns;
    /* Optional, REAL mode only: the owned in-process cabinet service. With it the
       image's own service object and service library run, and only the library's
       channel object is replaced by an exchange with this service. Without it REAL
       stops at the cabinet-service boundary as before. */
    fgo_arcade_service *arcade;
    fgo_device_service *devices; /* borrowed owned ordinary device provider */
    uint32_t cabinet_startup_mode; /* FGO_WHOLE_BOOT_STARTUP_*; only with arcade */
    uint32_t portable_owned_click_fixture; /* explicit owned input test only; not a mode override */
    fgo_portable_capabilities portable_capabilities; /* immutable profile3 restrictions */
    fgo_portable_options portable_options; /* profile3 only; closing/title off by default */
    /* Optional, profile3 only: the owned virtual card reader of the local profile (borrowed). With it the
       image's own AimeUnit contract is answered by that reader; without it the reader stays the null
       adapter and the card-read screen waits for a card that never comes. */
    fgo_local_reader *portable_reader;
    /* Test/validation only (env FGO_PORTABLE_OWNED_TERMS=1): a labelled pointer script that scrolls and answers the new-player
       terms window through the same InputService path as native events. Never part of normal play. */
    uint32_t portable_owned_terms_fixture;
    /* Test only: returning SEL_PLAYER_INFO Continue gesture through InputService.
       Reads the original live rectangle; never sets task results or states. */
    uint32_t portable_owned_returning_fixture;
    /* Optional, profile3 only: the durable local storage that receives the provisional Master record (name and gender read from the
       game's player record at the first-summon stop). Borrowed; read and write both set or both null. */
    fgo_arcade_storage portable_master_storage;
    /* Optional, profile3 only (env FGO_PORTABLE_LOCAL_SUMMON=1): the PC-native first summon. The pd_registration answer comes from the native starter
       policy and the adapter's card stamps from the install-scoped value built from portable_local_seed (the local profile id). Opt-in test/dev path.
       A registered Master is stored only after the original consumer accepted the result. Never the original server's rules. */
    uint32_t portable_local_summon;
    uint32_t portable_local_seed;
    /* Profile3 only: the directory of the selected language pack (language_pack.h), null = the game's own Japanese.
       Its executable text is applied to the mapped image before guest code runs; its rom/ files are served by the file
       provider's language root (boot_files.h), which the caller configures with the same directory. */
    const char *portable_language_pack;
    /* Profile3 only: native gameplay input (game_input.h). The keyboard, mouse buttons and focus come from the owned
       presentation surface; the gamepad from this borrowed backend (null = no gamepad). Bindings are copied; null = defaults.
       Both feed the typed logical layer, whose frame is projected onto the game's own input record for player 0. */
    const fgo_game_bindings *portable_bindings;
    fgo_gamepad *portable_gamepad;
    /* Profile3 only: developer play session: the surface asks for the foreground and keyboard focus at start. */
    uint32_t portable_play;
    /* Test/validation only (env FGO_PORTABLE_OWNED_BATTLE=1): a labelled script that plays the first battle-tutorial lessons
       through the native input layers (key events into the logical layer, stick and buttons through a controlled gamepad
       backend, which must then be portable_gamepad). It reads the game's tutorial state and writes nothing to the game. */
    uint32_t portable_owned_battle_fixture;
    /* Profile3 play sessions, optional (borrowed): the PC front end's Master session service (src/runtime/frontend). With it the
       process starts with no Master: portable_reader was created without a profile and portable_master_storage is the service's
       forwarding store; the in-game main menu binds a slot, leads the game from its title to its card read, and releases the slot
       when the game returns to its attract mode. Null: the slot (if any) was bound for the whole process, as before. */
    struct fgo_master_session *portable_master_session;
} fgo_whole_boot_desc;
typedef struct {
    uint32_t version,mode,cabinetBoundaryBypassedForDiagnostics;
    uint32_t realMilestones,diagnosticMilestones,imageNonExecutable;
    uint64_t functionsExecuted,functionEntries,directCalls,indirectCalls,importsCalled;
    uint64_t staticInitializers,cInitializers,guestThreads,abiViolations;
    uint32_t failureRva,windowBound,graphicsReached,graphicsBridged;
    uint64_t atomicLockOperations,memoryXchgOperations,atomic128Operations;
    uint32_t workersCreated,workersJoined,firstWorkerCreatorRva,firstWorkerEntryRva,firstWorkerFunctions;
    uint32_t firstWorkerTlsInitialized,firstWorkerEhInitialized;
    uint32_t guestBuffersCreated;
    /* Resource addresses issued by the native device to guest queries, and
       guest address-range bindings resolved back onto a resident buffer. */
    uint32_t guestAddressQueries,guestAddressBuffersResident;
    uint64_t guestAddressRangesBound,guestAddressRangesCleared;
    uint32_t firstAddressQueryRva,firstAddressConsumerRva;
    /* Each address range the image binds is resolved through the portable API:
       [0] vertex, [1] index, [2] uniform. At every draw, each uniform point's current
       address form is compared with its current object form (buffer, offset, length);
       unpaired = only one of the two forms is set. */
    uint64_t addressRangesResolved[3],addressRangesUnresolved[3],addressRangeMaxBytes[3];
    uint64_t uniformRangePairsEqual,uniformRangePairsDifferent,uniformRangePairsUnpaired;
    /* Guest command stream, measured at the executor. Counts are of commands the
       translated image issued itself. */
    uint64_t streamCalls,streamErrors,streamDraws,streamPresents;
    uint64_t shaderStagesSubmitted,shaderStagesCompiled,shaderStagesFailed,programsSubmitted,programsLinked,programsFailed;
    uint64_t streamTextures,streamSamplers,streamTargets,streamRangesBound,streamRangesCleared;
    uint64_t vkImages,vkImageViews,vkTextureUploads,vkTextureUploadBytes,vkImageCopies,vkImageBarriers,vkDepthTargets;
    uint64_t vkShaderTranslations,vkPipelines,vkDescriptorPairs;
    uint32_t firstShaderCreatorRva,firstShaderStage,firstShaderBytes,firstShaderSourceInImage;
    uint32_t firstDrawRva,firstDrawFunctionRva,firstDrawMode,firstDrawCount,firstDrawInstances,firstDrawLoopPass;
    uint32_t firstDrawIndexed,firstDrawIndexType,firstDrawBatchCount;
    uint32_t firstPresentRva,loopPasses;
    uint64_t peekMessages;
    char firstDrawName[48],streamVocabulary[24];
    uint32_t stateManagerReached,subDataInitializeReached,subSystemStartupReached;
    uint32_t firstWorkerRoutineRvas[16];
    /* Standalone cabinet service (REAL with desc.arcade). Unserved: requests the
       service has no implementation for. Protected: requests never answered. */
    uint32_t arcadeServiceBound,arcadeFirstUnservedSet,arcadeFirstUnservedSubsystem,arcadeFirstUnservedTask;
    uint64_t arcadeExchanges,arcadeRequestsServed,arcadeRequestsUnserved,arcadeRequestsProtected,arcadeUnverifiedChanges;
    uint32_t systemStartupTaskReached,advertiseReached,systemStartupExitCallbackReached;
    /* What the game's own screens and start were seen to do (guest_watch.h says what each field is). */
    union { fgo_watch_facts watch; struct { FGO_WATCH_FACTS }; };
    uint32_t startupErrorInitReached,warningInitReached,advLogoInitReached,appErrorMainInitReached,appErrorSubInitReached,testModeInitReached;
    uint32_t startupUpdates,appErrorUpdates,warningUpdates,advertiseUpdates;
    /* Cabinet service start: the role the game asked for in its own start parameters. */
    uint32_t startParametersSeen,startParametersAccepted,lanInstallConfigured,lanInstallRole,settingsFileProvisioned,settingsFilePresent;
    /* In-process virtual LAN (REAL with a configured LAN interface): what the image's own
       socket calls did on it. Every count is of calls the translated image made. */
    uint32_t lanSegmentBound,lanSocketsLive,lanSocketsPeak,lanCallsRefused;
    uint64_t lanSocketsCreated,lanSocketsClosed,lanDatagramsSent,lanDatagramsDelivered,lanDatagramsBroadcast,lanDatagramsUnclaimed,lanDatagramsReceived;
    uint64_t lanStreamsListening,lanStreamsConnected,lanStreamsRefused,lanStreamsAccepted,lanStreamBytesSent,lanStreamBytesReceived,lanWaits,lanPolls;
    /* Separate game-oriented profile; never contributes REAL milestones. */
    uint32_t portableDataCompleted,portableTailPass;
    uint32_t portableModeStepCalls,portableModeInterventions,portableMenu;
    uint32_t portableAccountingUnitVtable,portableAccountingNull;
    uint32_t portableCapabilityProviderCalls,portableCapabilityManagerObserved,portableCapabilityMembersObserved;
    fgo_capability_record portableTitleCapabilityRecord,portableCapabilityRecord,portableCapabilityManagerRecord;
    uint32_t portableCapabilityMembers[5]; /* Aime, LanInstall, NetDelivery, Emoney, AimePay vtable RVAs */
    uint32_t portableMouseSinkInstalled,portableOwnedClickInjected,portableModeGameEntered;
    uint64_t portableInputRawCalls,portableInputEvents,portableInputDownEdges,portableInputUpEdges;
    /* Local profile reader (profile3): calls the image made on the virtual unit, by contract slot. */
    uint32_t portableReaderBound,portableReaderFirstStartPass,portableReaderFirstCardPass,portableReaderLastSlot;
    uint64_t portableReaderCalls,portableReaderStarts,portableReaderCards,portableReaderCancels,portableReaderFacadeCalls;
    uint32_t portableReaderLocalId; /* the local profile number the reader presents; 0 = none */
    uint32_t portableTermsScriptStart,portableTermsScriptEvents,portableTermsScriptDone;
    uint32_t portableFreePlayCardEntry;
    /* Digital deck (profile3): reads the original deck manager asked for, and what the local Master presented. */
    /* The image called exit() itself (its own shutdown sequence returned): the code it passed. */
    uint32_t guestExitCalled; int32_t guestExitCode;
    uint32_t portableDeckBound,portableDeckReads,portableDeckLastCards,portableDeckLastIssued,portableDeckLastOwned,portableDeckRefused;
    /* Audio (profile3): the owned period device the image's sound engine was given, and what it delivered. */
    uint32_t audioBound,audioInitialized,audioBackend,audioPeriodFrames,audioPeak,audioDeviceChannels,audioDeviceRate,audioUnsupportedCalls;
    uint64_t audioPeriods,audioAudiblePeriods,audioSilentPeriods,audioFramesPlayed,audioUnderrunFrames,audioDeviceErrors,audioPeriodsRefused,audioCaptureFrames;
    uint32_t portableLocalEntryCalls,portableLocalEntryStatus,portableLocalEntryPass; /* pre_start answered from the local profile */
    uint64_t portableCardSourceQueries,portableCardSourceAvailable; /* SelCardRead availability predicate 0x8895e0 */
    /* Native gameplay input (profile3): what the logical layer handed to the game's input record. */
    uint32_t gameInputBound,gameInputFocused,gameInputPadConnected,gameInputPadBackendPresent;
    uint64_t gameInputFrames,gameInputKeyEvents,gameInputFocusLosses,gameInputPadConnects,gameInputPadDisconnects;
    uint64_t gameInputLeverFrames,gameInputButtonFrames,gameInputPressEdges[FGO_ACTION_COUNT];
    uint64_t gameInputKeyboardFrames,gameInputPadFrames;
    /* Battle tutorial, read at the image's own progress function 0xde7380 (never written): highest lesson step seen,
       lessons the game itself reported cleared / timed out. */
    uint32_t tutorialObserved,tutorialStep,tutorialPhase,tutorialCleared,tutorialTimedOut;
    fgo_portable_tail portableTail;
    char failureCategory[80],failureSymbol[200];
} fgo_whole_boot_stats;
typedef struct {
    uint32_t imageReleased,threadsReleased,stacksReleased,tlsReleased,ehReleased;
    uint32_t tracesClosed,observerRemoved,syncReleased,handlesReleased;
    uint64_t exitRegistered,exitCompleted,exitFailed,guestAllocationsRetained;
    uint64_t dynamicSyncAllocated,dynamicSyncReleased;
    uint32_t allocationLifetimeVerified;
    uint32_t contextReleased,nativeCleanupStatus;
    uint32_t failedCallbackRva;
    char failureDetail[192];
} fgo_whole_boot_teardown;
fgo_status fgo_whole_boot_create(const fgo_whole_boot_desc *,fgo_whole_boot **);
fgo_status fgo_whole_boot_run(fgo_whole_boot *);
fgo_status fgo_whole_boot_snapshot(fgo_whole_boot *,fgo_whole_boot_stats *);
fgo_status fgo_whole_boot_destroy(fgo_whole_boot *,fgo_whole_boot_teardown *);
#ifdef __cplusplus
}
#endif
#endif
