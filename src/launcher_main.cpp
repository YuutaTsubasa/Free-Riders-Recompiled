// The launcher: the player picks the window, sound and advanced settings
// (kept in settings.ini beside it), then it starts the game with them and
// waits. Closing the game closes the launcher; if the game stops on its
// own, the launcher comes back with the end of game.log.
// Windows draws with Direct3D 11; Linux and Android with SDL's renderer.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <imm.h>
#include <shellapi.h>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#else
#include <SDL.h>
#ifdef __ANDROID__
#include <unistd.h>
#endif

#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"
#endif

#include "apple_window_restore.h"
#include "imgui_internal.h"
#include "installer.h"
#include "launcher_art.h"
#include "launcher_platform.h"
#include "camera_capture.h"
#include "kinect_sensor.h"
#include "kinect_preview.h"
#include "camera_preview_window.h"
#include "text_wrap.h"
#include "touch_scroll.h"
#include "voice_commands.h"
#include "achievements.h"
#include "achievement_progress.h"
#include "image_decode.h"
#include "launcher_settings.h"
#include "control_prompts.h"
#include "launcher_fonts.h"
#include "launcher_screen_fit.h"
#include "launcher_screen_keyboard.h"
#include "test_options.h"
#include "cpu_difficulty.h"
#include "video_driver.h"
#include "update_check.h"
#if defined(__linux__) && !defined(__ANDROID__)
#include "linux_desktop_entry.h"
#endif
#ifdef SFR_IOS
#include "disc_image_search.h"
#include "ios_screen.h"
#endif
#include "mod_loader.h"
#include "game_language.h"
#include "input_bindings.h"
#include "screenshot.h"
#include "pad_devices.h"
#include "launcher_sound.h"
#include "live_connect.h"
#include "sony_gamepad.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
#endif

namespace {
namespace fs = std::filesystem;

// ---------------------------------------------------------------- text
enum Text {
    TitleLine, Subtitle,
    TabDisplay, TabSound, TabGeneral, TabMotion, TabFiles,
    WindowSize, DesktopSize, DisplayMode, DisplayModeHint, DisplayBorderless, DisplayWindowed, VSync, VSyncHint, RenderResolution, RenderResolutionHint, OriginalScale, SharpScaling, SharpScalingHint,
    Sound, SoundHint, Volume,
    SkipMovies, SkipMoviesHint, SkipLogos, SkipLogosHint,
    VertexCache, VertexCacheHint, GpuPipeline, GpuPipelineHint, RaceEvery, RaceEveryHint, TitleStats, TitleStatsHint,
    CameraLabel, CameraHint, CameraHintOff, CameraHintKinect, CameraHintKinectV2, CameraOff, CameraMotion, CameraDevice, CameraDeviceHint, CameraNone,
    CameraTest, CameraTesting, CameraWorks, CameraSilent, CameraClosed, CameraMirror, CameraMirrorHint,
    CameraKinect, CameraKinectV2,
    V2View, V2ViewSensor, V2ViewFit, V2ViewIdeal, V2ViewHintSensor, V2ViewHintFit, V2ViewHintIdeal,
    V2Distance, V2DistanceHint, V2Height, V2HeightHint, V2Follow, V2FollowHint, V2Deadband, V2DeadbandHint,
    V2Advanced,
    KinectMissing,
    KinectNoRuntime, KinectNoSensor, KinectFailed, KinectDownload, KinectDownloadV2, KinectInstallHint,
    VoiceLabel, VoiceHint,
    KinectPreviewOpen, KinectPreviewClose, CameraPreviewOpen, CameraPreviewClose,
    CameraDebug, CameraDebugHint, MenuSteady, MenuSteadyHint, MenuSteadyOff,
    MouseCursor, MouseCursorHint, CursorGameOwn, BodyCursor, BodyCursorHint,
    ImageDirectory, ImageDirectoryHint, AssetDirectory, AssetDirectoryHint, Browse, Found, Missing, FilesHint,
    SaveDirectory, SaveDirectoryHint, SaveFound, SaveNone, SaveDefault, SaveOpen,
    StartGame, Quit, Defaults,
    MissingFiles, MissingGame, LaunchFailed, Ready,
    Stopped, StoppedDetail, BackToSettings, OpenLog,
    InstallSubtitle, InstallTitle, InstallIntro, ChooseIso, ChooseFolder, InstallFromDisc,
    SourceDisc, SourceFolder, SourceReady, SourceUnreadable, SourceNotADisc, SourceWrongGame,
    SourceFiles, InstallDestination, FreeSpace, NotEnoughSpace, Install, Later,
    StageChecking, StageCopying, StageDecoding, StageFinishing, Remaining, Cancel,
    InstallFailed, InstallCancelledText, InstalledTitle, InstalledText, OpenSettings, NoShaderTools,
    GuideSelect, GuideBack, GuideQuit, GuidePlay, GuideCancel, GuideTabs,
    QuitTitle, QuitText, CancelInstallTitle, CancelInstallText, Yes, No,
    UiSoundsLabel, UiSoundsHint, GraphicsBackendLabel, GraphicsBackendHint, GraphicsFallback,
    ShaderPack, ShaderPackHint, ChoosePack, InstallIntroFile, InstallFromImage, NoShaderPack,
    LanguageLabel, LanguageHint, LanguageSystem, LanguageEnglish, LanguageChinese, TouchLabel, TouchHint, TiltLabel, TiltHint, TiltLeanLabel, TiltLeanHint,
    BarSettings, BarInstaller, BarInstalling, BarStopped,
    TabControls, PlayerOneDevice, PlayerOneDeviceHint, PlayerTwoDevice, PlayerTwoDeviceHint,
    DeviceBoth, DeviceGamepad, DeviceKeyboard, DeviceOff,
    BindingSet, BindingSetHint, SetOneKeyboard, SetOnePad, SetTwoKeyboard, SetTwoPad,
    PressKey, PressButton, Unbound, ResetBindings, BindingsHint, SticksFixed,
    PlayerOneGamepad, PlayerTwoGamepad, GamepadHint, GamepadAutomatic, GamepadMissing,
    AvatarModel, AvatarModelHint, AvatarModelNone, AvatarModelMissing, AvatarModelImportFailed, Clear,
    AvatarAdd, AvatarRemove, AvatarNoModel, AvatarTypePath, AvatarMale, AvatarFemale, AvatarBodyHint,
    GameLanguageLabel, GameLanguageHint, VoiceLanguageLabel, VoiceLanguageHint, VoiceFollowsGame, TabAvatar,
    SectionLanguage, SectionPlayback, SectionReset, SectionRendering, SectionPerformance,
    SectionGameAudio, SectionLauncherAudio, SectionPlayer1, SectionPlayer2, SectionBindings, SectionTouch, SectionVoice,
    SectionResolution, WindowResolutionHint, SectionDiagnostics, ExportDiagnostics, ExportDiagnosticsHint,
    TabMods, SectionMods, ModsHint, ModsEmpty, ModsExternal, ModsRefresh, ModsOpenFolder, MoveUp, MoveDown,
    SectionOnline, OnlineLabel, OnlineHint, OnlineHostLabel, OnlineHostHint, OnlineServerLabel, OnlineServerHint,
    OnlineNameLabel, OnlineNameHint,
    OnlineTest, OnlineTesting, OnlineReachOk, OnlineReachOlder, OnlineReachNewer, OnlineReachBadAddress,
    OnlineReachNotFound, OnlineReachRefused, OnlineReachNoAnswer, OnlineReachUnexpected,
    OnlineFriendsEnter, OnlineNoAddress, OnlineFirewall, OnlineChecking, OnlineFailedTitle, OnlineFailedRetry,
    OnlineStartAnyway,
    CustomWindowSize, CustomWindowSizeRow, CustomWindowSizeHint,
    AspectModeLabel, AspectModeHint, AspectAuto, AspectOriginal,
    UiAlignLabel, UiAlignHint, UiAlignEdge, UiAlignCenter,
    MotionTrace, MotionTraceHint,
    InstallIntroIos,
    FrameskipLabel, FrameskipHint, FrameskipAuto, FrameskipAlways, FrameskipOff,
    TabTest, TestIntro, TestDefault, TestReset, TestActive, TestActiveNone,
    OnlinePasswordLabel, OnlinePasswordHint, OnlinePasswordHostHint, OnlineReachPasswordRequired, OnlineReachWrongPassword,
    FpsOverlay, FpsOverlayHint, FpsInset, FpsInsetHint, TouchNames, TouchNamesHint,
    TabAchievements, AchievementsSummary, AchievementsScore, AchievementsHint, AchievementsNoGame, AchievementsUnreadable,
    AchievementUnlocked, AchievementLocked, AchievementSecret, AchievementSecretHint, AchievementsPlayer,
    AchievementToasts, AchievementToastsHint, AchievementProgressText,
    SectionUnlocked, SectionLocked,
    HideKinectUi, HideKinectUiHint,
    SectionGestures, GesturesHint, ButtonPrompts, ButtonPromptsHint,
    GestureMove, GestureController, GestureKeyboard, GestureTouch, GesturesOf,
    SectionGameplay, SuperSonicBoard, SuperSonicBoardHint, SuperSonicAllTypes, SuperSonicAllTypesHint,
    CpuDifficulty, CpuDifficultyHint, CpuNewbie, CpuEasy, CpuNormal, CpuHard,
    PlainRaceLoading, PlainRaceLoadingHint,
    SectionDesktop, AppMenuLabel, AppMenuHint,
    SectionUpdates, CheckUpdatesLabel, CheckUpdatesHint, UpdateAvailable, UpdateDownload, UpdateNone,
    SectionTouchButtons, TouchButtonsHint, TouchButtonColumn, TouchShownColumn, TouchNameColumn,
    TouchRoleStick, TouchRoleRightStick, TouchRoleA, TouchRoleB, TouchRoleX, TouchRoleY,
    TouchRoleLb, TouchRoleRb, TouchRoleLt, TouchRoleRt, TouchRoleStart,
    SectionTouchLayout, TouchLayoutHint, TouchLayoutStickArea, TouchLayoutPick, TouchLayoutSize, TouchLayoutReset,
    TouchLayoutResetAll,
    SmoothMotion, SmoothMotionHint,
    AnisotropyLabel, AnisotropyHint, QualityOff, ShadowScaleLabel, ShadowScaleHint, ShadowFollow,
    MotionBlurLabel, MotionBlurHint,
    SectionScreenshots, ScreenshotsHint, ScreenshotKey, ScreenshotKeyHint, ScreenshotKeyTaken, ScreenshotPad,
    ScreenshotPadHint, ScreenshotFormat, ScreenshotFormatHint, ScreenshotFolder, ScreenshotFolderHint,
    PhotoMode, PhotoModeHint, PhotoKeyTaken, ScreenshotKeyPhoto, BindingPhotoKey,
    PadSwimming, PadSwimmingHint, PadSwimmingNkp, PadSwimmingOriginal,
    TextCount
};

// English, Traditional Chinese.
constexpr std::array<std::array<const char*, 2>, TextCount> texts{{
    {"Free Riders Recompiled", "Free Riders Recompiled"},
    {"Settings take effect when the game starts.", "設定會在遊戲啟動時套用。"},
    {"Graphics", "畫面與效能"},
    {"Sound", "音效"},
    {"General", "一般"},
    {"Motion input", "體感與攝影機"},
    {"Game files", "遊戲檔案"},
    {"Window resolution", "視窗解析度"},
    {"desktop", "桌面大小"},
    {"Display Mode", "顯示模式"},
    {"Borderless fills the screen without borders. Windowed uses the window size chosen below. Alt+Enter switches while playing.",
     "無邊框會以無邊框方式填滿整個螢幕；視窗則使用下方選擇的視窗大小。遊戲中可按 Alt+Enter 切換。"},
    {"Borderless", "無邊框"},
    {"Windowed", "視窗"},
    {"Vertical sync", "垂直同步"},
    {"Waits for the display between frames. The game never runs above 60 fps either way.",
     "每格畫面等待螢幕更新。無論是否開啟，遊戲都不會超過 60 fps。"},
    {"Render Size", "渲染尺寸"},
    {"Lower values reduce GPU load; higher values supersample for a sharper picture.",
     "較低值可減輕 GPU 負擔，較高值以超取樣讓畫面更銳利。"},
    {"Original (1280 x 720)", "原始（1280 x 720）"},
    {"Sharp scaling", "銳利縮放"},
    {"Enlarges the picture to the window by repeating pixels instead of smoothing them. Crisper at a low Render Size, blockier otherwise.",
     "把畫面放大到視窗時直接重複像素，不做平滑處理。渲染尺寸較低時較清楚，其他時候會比較有鋸齒感。"},
    {"Sound", "聲音"},
    {"Plays the game's sound on the default output device.", "在預設的輸出裝置播放遊戲聲音。"},
    {"Volume", "音量"},
    {"Skip movies", "略過影片"},
    {"Ends the opening and story movies after their first frames.", "開場與劇情影片只播放開頭便結束。"},
    {"Skip logos", "略過標誌畫面"},
    {"Starts at the title screen without the SEGA, Sonic Team and rating screens.", "啟動時不顯示 SEGA、Sonic Team 與分級畫面，直接進入標題畫面。"},
    {"Vertex cache", "頂點快取"},
    {"Keeps geometry that does not change on the GPU. Turn it off if models look out of date.",
     "將沒有變動的幾何資料保留在 GPU 上。若模型顯示不正確，可以關閉。"},
    {"Frame ahead", "提前一格"},
    {"Lets the graphics card work one frame behind the game. Turn it off if the picture flickers or looks wrong.",
     "讓顯示卡比遊戲晚一格工作。若畫面閃爍或顯示不正確，可以關閉。"},
    {"Draw every Nth race frame", "比賽中每 N 格繪製一次"},
    {"Above 1, a slower computer keeps the race at full speed with fewer frames drawn.",
     "大於 1 時，較慢的電腦也能維持比賽速度，但畫面較不流暢。"},
    {"Performance in the window title", "標題顯示效能數字"},
    {"The game window's title shows, every half second, the frame rate, the average and longest frame, the graphics and window size, and how often the Kinect or webcam body arrives. Applies on the next game launch.",
     "遊戲視窗的標題每半秒顯示 FPS、平均與最長畫格時間、繪圖後端、倍率與視窗大小，以及 Kinect 或 webcam 骨架每秒幾格。下次啟動遊戲時套用。"},
    {"Camera", "攝影機"},
    {"Webcam tracks your body for Player 1. Controller input takes priority; after 1.5 seconds idle, fresh camera tracking resumes. Lost tracking falls back to the controller. Player 2 keeps its assigned controller.",
     "「Webcam」追蹤你的身體來控制 1P。操作手把時優先接手，停止操作 1.5 秒後恢復攝影機追蹤；失去追蹤時退回手把。2P 保留原本指定的手把。"},
    {"No camera: the game is played with controllers and the keyboard.",
     "不使用攝影機：用手把或鍵盤遊玩。"},
    {"An Xbox 360 Kinect tracks the players' bodies, as on the console. Controllers still work in the menus.",
     "由 Xbox 360 版 Kinect追蹤玩家的身體，跟主機上一樣，選單中仍可使用手把。"},
    {"An Xbox One Kinect v2 tracks the players' bodies. Controllers still work in the menus.",
     "由 Xbox One 版 Kinect v2 追蹤玩家的身體，選單中仍可使用手把。"},
    {"Off", "關閉"},
    {"Webcam", "Webcam"},
    {"Which camera", "使用哪一台"},
    {"The camera to read, when the host has more than one.", "當電腦上有多台攝影機時，要讀取哪一台。"},
    {"No camera found", "找不到攝影機"},
    {"Test", "測試"},
    {"Looking...", "確認中..."},
    {"Pictures are arriving", "有畫面"},
    {"Opened, but no picture arrives", "開得起來，但沒有畫面"},
    {"This camera will not open", "這台攝影機打不開"},
    {"Mirrored camera", "攝影機畫面左右相反"},
    {"Turn this on when the camera shows you as a mirror does. With it wrong, raising one hand moves the other, and the cursor runs off the side of the screen.",
     "若攝影機畫面像照鏡子一樣左右相反，請開啟此項。設定相反時，舉起一隻手會動到另一隻，游標也會跑到畫面邊緣。"},
    {"Kinect", "Kinect"},
    {"Kinect v2", "Kinect v2"},
    {"Depth view", "深度視角"},
    {"Original", "原始"},
    {"Simulated", "模擬"},
    {"Recompiled", "Recompiled"},
    {"Hands the game the Kinect v2's view as it is.",
     "把 Kinect v2 的視角直接交給遊戲。"},
    {"Fits the Kinect v2's whole view into the game's own picture size.",
     "把 Kinect v2 的整個視野縮放成遊戲原本的畫面大小。"},
    {"A virtual Kinect standing level, at a set distance and height, that follows the players slowly.",
     "虛擬一台水平、固定距離與高度的 Kinect，並緩慢跟著玩家。"},
    {"Distance", "距離"},
    {"How far in front of the players the virtual camera stands. About 2.5 m suits the game best.",
     "虛擬攝影機在玩家前方多遠。約 2.5 公尺最適合遊戲。"},
    {"Height", "高度"},
    {"How high above the floor the virtual camera is.", "虛擬攝影機離地多高。"},
    {"Follow", "跟隨速度"},
    {"How many seconds the virtual camera takes to follow the players when they move. Larger is slower and steadier.",
     "玩家移動後，虛擬攝影機花幾秒跟上。數字越大越慢、越穩。"},
    {"Dead band", "死區"},
    {"The virtual camera ignores a player's movement inside this distance. 0 follows every movement.",
     "玩家在這個距離內移動時，虛擬攝影機不跟隨。設為 0 則每次移動都跟。"},
    {"Advanced settings", "進階設定"},
    {"No Kinect found", "找不到 Kinect"},
    {"No Kinect SDK is installed", "尚未安裝 Kinect SDK"},
    {"No Kinect connected", "沒有連接 Kinect"},
    {"Kinect found, but it will not start", "找到 Kinect，但無法啟動"},
    {"SDK 1.8 (Xbox 360)", "SDK 1.8（Xbox 360 版）"},
    {"SDK 2.0 (Kinect v2)", "SDK 2.0（Kinect v2）"},
    {"An Xbox 360 Kinect needs the full Kinect for Windows SDK 1.8 (the Runtime alone refuses it); a Kinect v2 needs SDK 2.0 and a USB 3.0 port. Install the one for your sensor, plug it in through its adapter, then open the preview again. If it still will not start, close other programs using the Kinect.",
     "Xbox 360 版 Kinect 需要完整的 Kinect for Windows SDK 1.8（只裝 Runtime 會被拒絕）；Kinect v2 需要 SDK 2.0 與 USB 3.0 連接埠。請安裝對應的 SDK，用轉接器接上感測器後再開啟一次預覽。若仍無法啟動，請關閉其他正在使用 Kinect 的程式。"},
    {"Voice commands", "語音指令"},
    {"Say the Kinect's commands again: start, OK, back, next, pause... in English or Chinese (開始、確定、返回、下一步、暫停…). Uses Windows speech recognition and the default microphone: make the Kinect's microphone array the default recording device to use it.",
     "恢復 Kinect 的語音指令：start、OK、back、next、pause……英文或中文都可以（開始、確定、返回、下一步、暫停…）。使用 Windows 語音辨識與預設麥克風：要用 Kinect 的麥克風陣列，請把它設為預設錄音裝置。"},
    {"Open preview", "開啟預覽"},
    {"Close preview", "關閉預覽"},
    {"Open preview", "開啟預覽"},
    {"Close preview", "關閉預覽"},
    {"Skeleton debug window", "骨架 Debug 視窗"},
    {"Shows only the skeleton received by the game, in front and side views, with no camera image. Closing this window does not stop the game. Changes apply on the next game launch.",
     "僅顯示遊戲收到的骨架，提供正面與側面視圖，不顯示攝影機影像。關閉此視窗不會停止遊戲。設定會在下次啟動遊戲時套用。"},
    {"Menu cursor steadying", "選單游標穩定"},
    {"A hand held still on a button still wanders a few millimetres, and the cursor with it. In the menus, movement inside this circle is ignored, and it has no effect while racing; a larger number is steadier but a little stickier. 0 turns it off.",
     "手停在按鈕上時仍會晃動幾公釐，游標也跟著抖。在選單時，手在這個圓圈內的移動會被忽略，比賽中無效；數字越大越穩定，但會稍微黏手，設為0關閉。"},
    {"Off", "關閉"},
    {"Menu cursor with a mouse or touch", "滑鼠／觸控的選單游標"},
    {"With a mouse or a finger, the game's cursor glides toward the pointer and gets there a moment later. Choose a number to put the cursor right under the pointer instead; a higher number lets the glowing ball trail a little behind it for a softer look. \"Game's own\" keeps the original feel. Menus only.",
     "用滑鼠或手指操作時，遊戲原本的游標會滑向指標，稍晚才到。選一個數字，游標就會直接停在指標下；數字越大，發光的球會稍微落後一點，看起來比較柔和。「遊戲原本」保持原來的手感。只在選單中有效。"},
    {"Game's own", "遊戲原本"},
    {"Menu cursor with your hand", "用手操作的選單游標"},
    {"The game's cursor glides toward where your hand points and gets there a moment later. Choose a number to put the cursor where your hand points instead: 0 follows the hand at once (quickest, but every tremble shows), higher numbers glide more. \"Game's own\" keeps the original feel. The steadying circle above still applies. Menus only.",
     "遊戲原本的游標會滑向手所指的位置，稍晚才到。選一個數字，游標就改成直接到手所指的位置：0 立刻跟上（最快，但每一點晃動都看得到），數字越大滑得越慢。「遊戲原本」保持原來的手感。上面的游標穩定圓圈仍然有效。只在選單中有效。"},
    {"Game code image", "遊戲程式映像"},
    {"The game's decoded code and data (complete.txt, image.bin).", "解碼後的遊戲程式與資料（complete.txt、image.bin）。"},
    {"Game data", "遊戲資料"},
    {"The files of the game disc (default.xex and its folders).", "遊戲光碟中的檔案（default.xex 與各資料夾）。"},
    {"Browse...", "瀏覽..."},
    {"Found", "已找到"},
    {"Not found", "找不到"},
    {"Installing from a disc image or folder fills in both.", "從光碟映像檔或資料夾安裝時，會自動設定這兩項。"},
    {"Save folder", "存檔目錄"},
    {"Where the game keeps its saves: <player>\\00000001\\SfrAllData.sav\\SfrAllData.sav inside it. Empty uses the save folder beside the launcher. Changes apply on the next game launch; copy the folder along when moving to another build.",
     "遊戲存放存檔的資料夾，存檔在其中的 <玩家>\\00000001\\SfrAllData.sav\\SfrAllData.sav。留空時使用啟動器旁的 save 資料夾。下次啟動遊戲時套用；換到另一個版本時請把整個資料夾一起複製過去。"},
    {"Save found", "有存檔"},
    {"No save yet", "還沒有存檔"},
    {"Use default", "使用預設"},
    {"Open folder", "開啟資料夾"},
    {"Start game", "開始遊戲"},
    {"Quit", "離開"},
    {"Restore defaults", "恢復預設值"},
    {"Game files are missing. See Game files.", "缺少遊戲檔案，請到「遊戲檔案」設定。"},
    {"The game program (sfr_cpu_diagnostic, or sfr_cpu_diagnostic_sse for a processor without AVX) is not beside the launcher.",
     "啟動器旁找不到遊戲程式（sfr_cpu_diagnostic；處理器沒有 AVX 時是 sfr_cpu_diagnostic_sse）。"},
    {"The game could not be started.", "無法啟動遊戲。"},
    {"Ready to play.", "準備就緒。"},
    {"The game stopped unexpectedly", "遊戲意外停止"},
    {"Exit code %u. The last lines of game.log:", "結束代碼 %u。以下是 game.log 的最後幾行："},
    {"Back to settings", "回到設定"},
    {"Open game.log", "開啟 game.log"},
    {"The game is installed once, from your own disc.", "遊玩前需要先從你自己的光碟安裝一次遊戲。"},
    {"Install the game", "安裝遊戲"},
    {"Choose your Sonic Free Riders disc image (.iso) or a folder with the disc's files. "
     "They are copied beside the launcher and the game's code is prepared from them.",
     "請選擇 Sonic Free Riders 的光碟映像檔（.iso），或含有光碟檔案的資料夾。"
     "檔案會複製到啟動器旁，並從中準備遊戲程式。"},
    {"Choose disc image...", "選擇光碟映像檔..."},
    {"Choose folder...", "選擇資料夾..."},
    {"Install from a disc image or folder...", "從光碟映像檔或資料夾安裝..."},
    {"Disc image", "光碟映像檔"},
    {"Folder", "資料夾"},
    {"Sonic Free Riders (USA / Europe) found.", "已找到 Sonic Free Riders（美版／歐版）。"},
    {"It cannot be read.", "無法讀取。"},
    {"It is not an Xbox 360 game disc (default.xex is missing).", "這不是 Xbox 360 遊戲光碟（找不到 default.xex）。"},
    {"It is another game or version. Only the USA / Europe disc is supported.", "這是其他遊戲或版本。目前只支援美版／歐版光碟。"},
    {"%zu files, %.2f GB", "%zu 個檔案，%.2f GB"},
    {"Installs to", "安裝位置"},
    {"%.1f GB free, %.1f GB needed", "可用 %.1f GB，需要 %.1f GB"},
    {"There is not enough free space on this drive.", "此磁碟的可用空間不足。"},
    {"Install", "安裝"},
    {"Later", "稍後"},
    {"Checking the source...", "正在檢查來源..."},
    {"Copying the game files...", "正在複製遊戲檔案..."},
    {"Preparing the game's code...", "正在準備遊戲程式..."},
    {"Finishing...", "即將完成..."},
    {"About %d:%02d left", "約剩 %d:%02d"},
    {"Cancel", "取消"},
    {"The installation failed:", "安裝失敗："},
    {"The installation was cancelled. Nothing was changed.", "已取消安裝，沒有變更任何檔案。"},
    {"Installation complete", "安裝完成"},
    {"Sonic Free Riders is ready. You can change the settings at any time before playing.",
     "Sonic Free Riders 已準備就緒。開始遊戲前隨時可以調整設定。"},
    {"Settings", "設定"},
    {"Neither the shader tools (out/tools/shader-translator) nor a shaders.pack were found: the game will draw without shaders.",
     "找不到著色器工具（out/tools/shader-translator）或 shaders.pack，遊戲將無法正確繪製。"},
    {"Select", "選擇"},
    {"Back", "返回"},
    {"Quit", "離開"},
    {"Play", "開始遊戲"},
    {"Cancel", "取消"},
    {"Category", "切換分類"},
    {"Quit the launcher?", "要離開啟動器嗎？"},
    {"Your settings are kept for next time.", "設定會保留到下次使用。"},
    {"Stop the installation?", "要停止安裝嗎？"},
    {"The files copied so far are removed; an earlier installation stays as it was.",
     "已複製的檔案會被移除，先前的安裝維持原樣。"},
    {"Yes", "是"},
    {"No", "否"},
    {"Launcher sounds", "啟動器音效"},
    {"The short sounds this launcher makes when you move and choose.", "在啟動器中移動與選擇時的提示音。"},
    {"Graphics backend", "繪圖後端"},
    {"Choose Vulkan (default) or D3D12. Direct3D 11 (experimental) is for older graphics chips with neither, such as Intel HD 4000 and 4600. Changes apply the next time you start the game.",
     "選擇 Vulkan（預設）或 D3D12。Direct3D 11（實驗性）給兩者都沒有的舊顯示晶片，例如 Intel HD 4000、4600。下次啟動遊戲時生效。"},
    {"The graphics driver could not start this graphics backend. On an older graphics chip (such as Intel HD 4000 or 4600), try Graphics > Graphics backend > Direct3D 11 (experimental).",
     "顯示驅動程式無法啟動這個繪圖後端。若是較舊的顯示晶片（例如 Intel HD 4000、4600），請試試「畫面與效能 > 繪圖後端 > Direct3D 11 (experimental)」。"},
    {"Shader pack", "著色器包"},
    {"shaders.pack: the shaders compiled on a computer (python scripts/pack_shaders.py). The game needs it where it cannot compile shaders itself, as on phones.",
     "shaders.pack：在電腦上編好的著色器（python scripts/pack_shaders.py）。在無法自行編譯著色器的地方（例如手機）需要它。"},
    {"Choose shaders.pack...", "選擇 shaders.pack..."},
    {"Choose your Sonic Free Riders disc image (.iso). Its files are copied into the app's storage and the game's code is prepared from them.",
     "請選擇 Sonic Free Riders 的光碟映像檔（.iso）。檔案會複製到 app 的儲存空間，並從中準備遊戲程式。"},
    {"Install from a disc image...", "從光碟映像檔安裝..."},
    {"shaders.pack is missing: the game will draw without shaders. Choose one under Game files.",
     "找不到 shaders.pack，遊戲將無法正確繪製。請在「遊戲檔案」選擇一個。"},
    {"Launcher language", "啟動器語言"},
    {"The launcher's language. Choose the game's language separately below.", "啟動器的語言；遊戲語言可在下方另外設定。"},
    {"System language", "系統語言"},
    {"English", "English"},
    {"繁體中文", "繁體中文"},
    {"Touch controls", "觸控按鈕"},
    {"Buttons over the game for playing without a controller.", "在遊戲畫面上顯示按鈕，沒有手把也能遊玩。"},
    {"Tilt to steer", "傾斜轉彎"},
    {"In a race, turn the phone like a steering wheel.", "比賽中把手機當方向盤左右傾斜來轉彎。"},
    {"Tilt to kick", "傾斜踢地加速"},
    {"In a race, a quick tip of the phone's top edge away from you is a kick dash (X). Tip it back to kick again.",
     "比賽中把手機上緣快速往外傾一下就是踢地加速（X）。傾回來後才能再踢一次。"},
    {"SETTINGS", "設定"},
    {"INSTALLER", "安裝"},
    {"INSTALLING", "安裝中"},
    {"STOPPED", "已停止"},
    {"Controls", "控制器與按鍵"},
    {"Player 1", "1P"},
    {"What the first player uses. The keyboard has always been there behind the controller; leaving it there costs nothing.",
     "第一位玩家用什麼操作。鍵盤一直都在手把後面備著，留著它沒有壞處。"},
    {"Player 2", "2P"},
    {"What the second player uses in two-player modes such as Tag Race and Free Race. A second controller works without changing anything here.",
     "第二位玩家在 Tag Race、Free Race 等雙人模式用什麼操作。接上第二支手把就能玩，這裡不用改。"},
    {"Controller and keyboard", "手把與鍵盤"},
    {"Controller", "手把"},
    {"Keyboard", "鍵盤"},
    {"Nobody", "沒有"},
    {"Buttons for", "設定按鍵"},
    {"Which set of buttons the list below changes.", "下面的列表要改哪一組按鍵。"},
    {"Player 1 keyboard", "1P 鍵盤"},
    {"Player 1 controller", "1P 手把"},
    {"Player 2 keyboard", "2P 鍵盤"},
    {"Player 2 controller", "2P 手把"},
    {"Press a key...", "請按一個鍵..."},
    {"Press a button...", "請按一個按鈕..."},
    {"none", "無"},
    {"Reset these", "還原這組"},
    {"Choose a button to change it, then press what you want it to be. The two players share one keyboard, so their keys must differ.",
     "點一個按鍵再按下你想用的鍵就會換掉。兩位玩家共用一個鍵盤，所以按鍵不能重複。"},
    {"The sticks stay the sticks: a controller's sticks are positions, not presses.",
     "類比搖桿維持原樣：搖桿讀的是位置，不是按下與否。"},
    {"Player 1 controller", "1P 用哪一支手把"},
    {"Player 2 controller", "2P 用哪一支手把"},
    {"Which controller this player holds. While it is plugged in it is theirs, wherever the computer lists it; unplugged, they wait for it rather than taking somebody else's.",
     "這位玩家拿哪一支手把。只要它插著就是這位玩家的，不管電腦把它排在第幾個；拔掉的話這位玩家就等它，不會去搶別人的。"},
    {"Whichever is first", "自動（依順序）"},
    {"not plugged in", "目前沒插著"},
    {"Avatar model", "Avatar 模型"},
    {"Add VRM or GLB models and choose the one to use, then select AVATAR in either player's character menu. The game shows one avatar, so one model is used at a time; the others stay in the list. Choose Male or Female for each model: the game gives them different gear and boards. Changes apply on the next game launch. Unsupported models are skipped; see game.log for details.",
     "加入 VRM 或 GLB 模型並選擇要使用的一個，再由任一玩家在角色選單選 AVATAR。遊戲一次只顯示一個 Avatar，所以一次使用一個模型，其他模型會留在清單中。請替每個模型選擇男性或女性：遊戲會給它們不同的裝備和滑板。設定於下次啟動遊戲時套用。不支援的模型會略過，詳細資訊請查看 game.log。"},
    {"No custom model", "未選擇自訂模型"},
    {"Model file not found. Choose another model or remove this one.", "找不到模型檔案，請選擇其他模型或移除這個項目。"},
    {"Could not import the model. Your previous selection is unchanged.", "無法匯入模型，已保留原本的選擇。"},
    {"Clear", "清除"},
    {"Add model...", "加入模型..."},
    {"Remove", "移除"},
    {"Don't use a custom model", "不使用自訂模型"},
    {"Or type a model's path and press Enter", "或輸入模型路徑後按 Enter"},
    {"Male", "男性"},
    {"Female", "女性"},
    {"The game gives a male and a female Avatar different gear and boards. The model file does not say which it is, so choose it for each model.",
     "遊戲裡男性與女性 Avatar 的裝備和滑板不同。模型檔案本身沒有記錄性別，請替每個模型選擇。"},
    {"Game language", "遊戲語言"},
    {"Choose the game's language independently of the launcher. System language follows your OS; unsupported languages use English. Applies when the game starts.",
     "獨立選擇遊戲語言。「系統語言」依照作業系統設定，不支援時使用英文。於下次啟動遊戲時套用。"},
    {"Voice language", "語音語言"},
    {"The recorded voices, apart from the text: for example Japanese text (or a translation mod that replaces it) with English voices. The disc has English and Japanese voices; the few lines only one of them has stay silent in the other. Applies when the game starts.",
     "與文字分開選擇角色語音：例如日文文字（或取代日文的翻譯 MOD）配英文語音。光碟只有英文與日文語音，少數只有其中一種才有的台詞，在另一種語言下不會發聲。於下次啟動遊戲時套用。"},
    {"Same as the game", "跟隨遊戲語言"},
    {"Avatar models", "Avatar 模型"},
    {"Languages", "語言"},
    {"Movies", "影片"},
    {"Restore defaults", "還原設定"},
    {"Rendering", "渲染畫質"},
    {"Advanced performance options", "進階效能選項"},
    {"Game audio", "遊戲音效"},
    {"Launcher audio", "啟動器提示音"},
    {"Player 1", "玩家 1"},
    {"Player 2", "玩家 2"},
    {"Button and key bindings", "按鍵綁定"},
    {"Touch and tilt", "觸控與傾斜"},
    {"Voice commands", "語音指令"},
    {"Resolution", "解析度"},
    {"Output size in windowed mode; the desktop size until you choose another. Borderless uses the display size. Render Size scales the image detail from it.",
     "視窗模式下的輸出大小，未選擇前為桌面大小；無邊框模式使用螢幕尺寸。畫面精細度由下方的渲染尺寸依此比例決定。"},
    {"Diagnostics", "診斷紀錄"},
    {"Export diagnostic ZIP", "匯出診斷 ZIP"},
    {"After playing, save the latest game log, performance settings and device information. Export before starting another game. Logs may contain local file paths.",
     "遊玩後儲存最近一次的遊戲紀錄、效能設定與裝置資訊。請在下次啟動遊戲前匯出；紀錄可能包含本機檔案路徑。"},
    {"Mods", "模組"},
    {"Mods", "模組"},
    {"Put each mod in its own folder in the mods folder below, with a mod.ini (HedgeModManager's format). Files in a mod replace the game's files at the same paths. Mods higher in the list win.",
     "把每個模組放在下方 mods 資料夾裡各自的資料夾，並附上 mod.ini（HedgeModManager 的格式）。模組裡的檔案會取代遊戲中相同路徑的檔案；清單中越上面的模組優先。"},
    {"No mods found yet.", "目前還沒有模組。"},
    {"HedgeModManager (or another tool) manages the mods: its cpkredir.ini is beside the launcher. Use that tool, or delete cpkredir.ini to manage them here.",
     "模組由 HedgeModManager（或其他工具）管理：啟動器旁有它的 cpkredir.ini。請用該工具，或刪除 cpkredir.ini 改在這裡管理。"},
    {"Refresh", "重新整理"},
    {"Open mods folder", "開啟 mods 資料夾"},
    {"Up", "上移"},
    {"Down", "下移"},
    {"Online play", "線上遊玩"},
    {"Xbox LIVE", "Xbox LIVE"},
    {"Plays the game's Xbox LIVE mode (Quick Match, Create Match) through this project's own server instead of Microsoft's. Everyone must use the same server.",
     "透過本專案自己的伺服器（不是微軟的）使用遊戲的 Xbox LIVE 模式（快速配對、建立對戰）。所有人必須連到同一台伺服器。"},
    {"Host the server", "由這台裝置當伺服器"},
    {"Runs the server inside this game. The others enter this device's local IP address (port 47800 must be reachable).",
     "在這個遊戲裡執行伺服器。其他人輸入這台裝置的區網 IP 位址（需能連到連接埠 47800）。"},
    {"Server address", "伺服器位址"},
    {"The host's IP address or name, optionally with :port (default 47800). Ignored while hosting.",
     "主持者的 IP 位址或名稱，可加上 :連接埠（預設 47800）。自己當伺服器時不使用。"},
    {"Online name", "線上名稱"},
    {"The gamertag the others see: up to 15 English letters, digits or signs, as on Xbox. Saves stay with your profile.",
     "其他玩家看到的玩家名稱：最多 15 個英文字母、數字或符號（和 Xbox 一樣）。存檔仍跟著原本的設定檔。"},
    {"Test connection", "測試連線"},
    {"Checking...", "檢查中…"},
    {"Connected: the server at %s answers.", "連線成功：%s 的伺服器有回應。"},
    {"Connected to %s, but the host runs an older release. Use the same version on both devices.",
     "已連到 %s，但主持者用的是較舊的版本。請兩台裝置使用相同版本。"},
    {"Connected to %s, but the host runs a different release. Use the same version on both devices.",
     "已連到 %s，但主持者用的是不同的版本。請兩台裝置使用相同版本。"},
    {"Enter the host's IP address, such as 192.168.1.10, optionally with :port.",
     "請輸入主持者的 IP 位址，例如 192.168.1.10，可加上 :連接埠。"},
    {"Address not found. Check the address the host gave you.", "找不到這個位址。請確認主持者給你的位址。"},
    {"%s is there, but no server runs on port %u. The host's game must be running with \"Host the server\" on.",
     "%s 有回應，但連接埠 %u 上沒有伺服器。主持者的遊戲必須已啟動，並開啟「由這台裝置當伺服器」。"},
    {"No answer from %s. The host's game must be running with \"Host the server\" on, both devices on the same network, and port %u (TCP and UDP) allowed through the host's firewall.",
     "%s 沒有回應。主持者的遊戲必須已啟動並開啟「由這台裝置當伺服器」，兩台裝置要在同一個網路，且主持者的防火牆要允許連接埠 %u（TCP 與 UDP）。"},
    {"Something answered at %s, but it is not a Free Riders server, or it is a different version.",
     "%s 有回應，但它不是 Free Riders 伺服器，或是不同的版本。"},
    {"Friends enter: %s", "朋友請輸入：%s"},
    {"This device has no network address yet. Connect it to the same network as your friends.",
     "這台裝置目前沒有網路位址。請連上與朋友相同的網路。"},
    {"The first time you host, Windows may ask whether to let the game through its firewall. Allow it, or your friends cannot connect.",
     "第一次當伺服器時，Windows 可能會詢問是否允許遊戲通過防火牆。請選擇允許，否則朋友無法連線。"},
    {"Checking the online server...", "正在檢查線上伺服器…"},
    {"Can't reach the server", "無法連到伺服器"},
    {"If you start anyway, the game keeps trying every few seconds, and Xbox LIVE opens once the server answers.",
     "若仍要啟動，遊戲會每隔幾秒再試著連線，連上伺服器後就能進入 Xbox LIVE。"},
    {"Start anyway", "仍要啟動"},
    {"Custom", "自訂"},
    {"Custom window size", "自訂視窗大小"},
    {"Width and height in pixels (160 to 16384). Press Enter or leave the box to apply.",
     "寬度與高度（像素，160 到 16384）。按 Enter 或離開輸入框後套用。"},
    {"Aspect Ratio", "畫面比例"},
    {"Auto adapts the picture to the window or display. 16:9 keeps the original picture.",
     "自動會依視窗或螢幕形狀調整畫面；原始則維持遊戲原本的 16:9 畫面。"},
    {"Auto", "自動"},
    {"16:9", "原始"},
    {"UI Alignment Mode", "介面對齊"},
    {"Edge places the race HUD's side groups at the screen edges; Center keeps the HUD centered. Only used with Auto.",
     "外緣會把比賽 HUD 的左右群組放在螢幕邊緣；中央則讓 HUD 集中在畫面中央。僅在比例為自動時有效。"},
    {"Edge", "外緣"},
    {"Center", "中央"},
    {"Motion trace", "體感追蹤紀錄"},
    {"Writes what the sensor saw and what the game made of it into game.log, as numbers only (no pictures). Turn it on to report a motion problem, play once, and attach game.log.",
     "把感應器看到的動作與遊戲的判斷以數字寫進 game.log（不含任何影像）。回報體感問題時開啟，玩一次後附上 game.log。"},
    {"Choose your Sonic Free Riders disc image (.iso), or copy it with the Files app to On My iPhone > Free Riders, "
     "where the launcher finds it. Its files are copied into the app's storage and the game's code is prepared from them.",
     "請選擇 Sonic Free Riders 的光碟映像檔（.iso），或用「檔案」App 把它放進「我的 iPhone › Free Riders」，"
     "啟動器會在那裡找到它。檔案會複製到 app 的儲存空間，並從中準備遊戲程式。"},
    {"Frame skipping", "略過畫格"},
    {"When a race falls behind, frames are run without being drawn so it keeps its speed. Auto skips only when that "
     "catches up. Always when behind also skips on a slower CPU: closer to full speed, fewer frames shown. Off draws "
     "every frame.",
     "比賽跟不上時，部分畫格只執行不繪製，以維持比賽速度。自動只在能追上時略過；落後時一律略過在較慢的 CPU "
     "上也會略過，速度更接近正常，但畫面較不流暢；關閉則每格都繪製。"},
    {"Auto", "自動"},
    {"Always when behind", "落後時一律略過"},
    {"Off", "關閉"},
    {"Test options", "測試選項"},
    {"Switches for finding the cause of a problem. Change one only when a GitHub issue asks you to, then play "
     "and attach game.log, which lists the ones in use. Leave them at Default otherwise. Changes apply on the "
     "next game launch.",
     "用來找出問題原因的開關。請只在 GitHub 的 issue 要求時才變更，然後遊玩並附上 game.log（其中會列出使用中的"
     "選項）。其他時候請保持預設。設定於下次啟動遊戲時套用。"},
    {"Default", "預設"},
    {"Reset all test options", "全部恢復預設"},
    {"Test options not at Default: %d", "不是預設值的測試選項：%d 個"},
    {"All test options are at Default.", "所有測試選項都是預設值。"},
    {"Password", "密碼"},
    {"The server's room password, if it has one. Leave empty for none. It is sent unencrypted: don't reuse a password you use elsewhere.",
     "伺服器的房間密碼（如果有設定）。沒有就留空。密碼以未加密方式傳送：請勿使用你在其他地方用的密碼。"},
    {"Friends must enter this password to join. Leave empty to let anyone on the network join. It is sent unencrypted: don't reuse a password you use elsewhere.",
     "朋友必須輸入這個密碼才能加入。留空則網路上的任何人都能加入。密碼以未加密方式傳送：請勿使用你在其他地方用的密碼。"},
    {"The server at %s needs a password. Enter it under Password.",
     "%s 的伺服器需要密碼。請在「密碼」欄位輸入。"},
    {"The server at %s answered, but the password is wrong. Ask the host for the right one.",
     "%s 的伺服器有回應，但密碼錯誤。請向主持者確認正確的密碼。"},
    {"Show FPS", "顯示 FPS"},
    {"A frame-rate counter in the game's upper left corner, updated twice a second. Applies on the next game launch.",
     "在遊戲畫面左上角顯示每秒影格數，每半秒更新一次。設定於下次啟動遊戲時套用。"},
    {"FPS counter inset", "FPS 位置內縮"},
    {"How far the counter sits from the corner, in percent of the screen height. Raise it if rounded screen corners cut it off.",
     "計數器離角落多遠（螢幕高度的百分比）。若被螢幕圓角切掉就調高。"},
    {"Button names", "按鈕名稱"},
    {"Show A, B, X, Y and the other names on the touch buttons.", "在觸控按鈕上顯示 A、B、X、Y 等名稱。"},
    {"Achievements", "成就"},
    {"%d of %d unlocked", "已解鎖 %d / %d"},
    {"%d / %d G", "%d / %d G"},
    {"The game awards these to the signed-in player as you play, with no Xbox network needed. They are kept with that player's saves, in achievements.txt.",
     "遊戲進行中會把成就頒給已登入的玩家，不需要 Xbox 網路。成就跟該玩家的存檔放在一起（achievements.txt）。"},
    {"Install the game files to see the achievements.", "安裝遊戲檔案後即可查看成就。"},
    {"The achievement list could not be read from the game files (%s).", "無法從遊戲檔案讀取成就清單（%s）。"},
    {"Unlocked %s", "%s 解鎖"},
    {"Locked", "未解鎖"},
    {"Secret achievement", "隱藏成就"},
    {"Keep playing to reveal it.", "繼續遊玩來揭曉。"},
    {"Player: %s", "玩家：%s"},
    {"Achievement notifications", "成就通知"},
    {"Show a notification in the game when an achievement unlocks. The achievements page opens in the game at any time: click both sticks in (L3 + R3), press F1 on the keyboard, or tap with three fingers.",
     "解鎖成就時在遊戲中顯示通知。遊戲中隨時可以打開成就頁面：同時按下兩個類比搖桿（L3 + R3）、按鍵盤 F1，或用三指輕點。"},
    {"Progress: %u / %u", "進度：%u / %u"},
    {"Unlocked", "已解鎖"},
    {"Locked", "未解鎖"},
    {"Hide Kinect icons", "隱藏 Kinect 圖示"},
    {"Without a camera, hides the Kinect's player figure, its sensor icon and the microphone bar at the top of the menus, races and story scenes: they only show what a Kinect sees and hears. With Voice commands on, the microphone bar stays. Always shown with a camera.",
     "未使用攝影機時，隱藏選單、比賽與劇情畫面上方的 Kinect 玩家人形、感應器圖示與麥克風列；它們只表示 Kinect 看到與聽到的狀態。開啟語音指令時保留麥克風列。使用攝影機時一律顯示。"},
    {"What each button does", "各按鍵的功能"},
    {"The game was made for Kinect. These are its body moves as this port maps them, with the buttons set below. When the game shows a figure doing a pose (spread your arms to fly, lean, ...), the prompt under it names the same button.",
     "原版遊戲是用 Kinect 體感操作的。下表是這個移植版把各種身體動作對應到的按鍵（依照下方的按鍵設定）。遊戲顯示示範姿勢的小人時（張開雙臂飛行、身體傾斜等），下方的提示也會顯示同一個按鍵。"},
    {"Button prompts", "按鍵提示"},
    {"Under the game's pose figures, shows the button to press for a player on a controller, the keyboard or the touch controls. Never shown for a Kinect or camera player.",
     "在遊戲的示範姿勢小人下方，顯示用手把、鍵盤或觸控的玩家要按的按鍵。使用 Kinect 或攝影機的玩家不會顯示。"},
    {"Move", "動作"},
    {"Controller", "手把"},
    {"Keyboard", "鍵盤"},
    {"Touch", "觸控"},
    {"Show the buttons of", "顯示誰的按鍵"},
    {"Gameplay", "遊戲玩法"},
    {"Super Sonic: stay on the board", "超級索尼克：維持踩板型態"},
    {"With the Chaos Emeralds, Super Sonic keeps riding his board: a kick dash no longer turns him into the flying form, which uses up a ring every third of a second. Online races are left as the original. Off, the game behaves as the original.",
     "使用 Chaos Emeralds 時，超級索尼克會一直踩著板子：踢地加速（Kick Dash）不會再讓他變成飛行型態（飛行型態每三分之一秒消耗一個 Ring）。線上對戰時不會套用。關閉時與原版相同。"},
    {"Super Sonic: all types on the board", "超級索尼克：踩板時擁有全部類型"},
    {"While he stays on the board, Super Sonic can also grind rails, fly through the flight rings and break objects, as with the Omnipotence gear. Only for players, not computer racers, and off in online races.",
     "維持踩板型態時，超級索尼克也能像使用 Omnipotence 一樣滑鐵軌、穿過飛行圈與撞破物件。只有玩家有效，電腦對手不會；線上對戰時不會套用。"},
    {"CPU difficulty", "電腦對手難度"},
    {"How fast the computer racers ride in Free Race. Newbie and Easy keep them from riding far above their top speed, so they fall behind; Hard lets them keep your pace and pass you. Story, other modes and online races are left as the original.",
     "自由賽中電腦對手騎得多快。新手與簡單會限制他們不能遠超過自己的最高速度，因此會落後；困難會讓他們跟上你的速度並超越你。故事模式、其他模式與線上對戰維持原版。"},
    {"Newbie", "新手"},
    {"Easy", "簡單"},
    {"Normal (original)", "普通（原版）"},
    {"Hard", "困難"},
    {"Plain race loading screen", "簡化比賽前的載入畫面"},
    {"The loading screen before each race shows only black and Now Loading in its corner, instead of Omochao and the practice of Kinect moves. The race starts as it would without it. Works with and without a Kinect or camera. Off, the game behaves as the original.",
     "每場比賽前的載入畫面只顯示黑色背景與角落的 Now Loading，不再顯示 Omochao 與 Kinect 動作的練習。比賽照常開始。有沒有使用 Kinect 或攝影機都可以開啟。關閉時與原版相同。"},
    {"Desktop", "桌面"},
    {"Add to application menu", "加入應用程式選單"},
    {"Lists Free Riders Recompiled in your desktop's application menu, starting this launcher from where it is now (~/.local/share/applications; it follows the folder if you move it). Off removes the entry.",
     "把 Free Riders Recompiled 加入桌面環境的應用程式選單，從啟動器現在的位置啟動它（~/.local/share/applications；資料夾搬走後會跟著更新）。關閉會移除這個項目。"},
    {"Updates", "更新"},
    {"Check for updates", "檢查更新"},
    {"At most once an hour the launcher asks GitHub whether a newer release is out (the request carries only the launcher's name and version). "
     "If there is one, a button at the top opens its download for this device in your browser; nothing is downloaded or installed by itself.",
     "啟動器每小時最多向 GitHub 查詢一次是否有新版本（請求只帶啟動器的名稱與版本）。有新版本時，上方會出現按鈕，"
     "在瀏覽器開啟適合這台裝置的下載檔；不會自動下載或安裝任何東西。"},
    {"Version %s is available", "版本 %s 已推出"},
    {"Download", "下載"},
    {"You have the newest version (%s).", "已是最新版本（%s）。"},
    {"Customise touch buttons", "自訂觸控按鈕"},
    {"Hide a button you do not use, or only its name. A hidden button does not react: touching where it was is touching empty screen. "
     "With the stick hidden, tilting still steers. Button names off above hides every name.",
     "隱藏用不到的按鈕，或只隱藏它的名稱。隱藏的按鈕不會反應，按在原本的位置就跟按在空白畫面一樣。"
     "隱藏搖桿後仍可傾斜轉彎。上方的「按鈕名稱」關閉時，所有名稱都會隱藏。"},
    {"Button", "按鈕"},
    {"Shown", "顯示"},
    {"Name", "名稱"},
    {"Stick: steer, lean; menus: move", "搖桿：轉彎、傾身；選單：移動"},
    {"Right stick: reach, raise hands", "右搖桿：伸手、舉起雙手"},
    {"Jump (hold to crouch)", "跳躍（按住蹲下）"},
    {"Brake, grab; menus: back", "煞車、抓住；選單：返回"},
    {"Kick dash", "踢地加速"},
    {"Stance", "切換站姿"},
    {"Punch left (power skill)", "向左出招（Power Skill）"},
    {"Punch right (power skill)", "向右出招（Power Skill）"},
    {"Hold hands (Tag Race)", "牽手（Tag Race）"},
    {"Use or shake an item", "使用或搖晃道具"},
    {"Pause", "暫停"},
    {"Move and resize touch buttons", "移動與縮放觸控按鈕"},
    {"Drag a button to move it. Touch one to choose it, then change its size or reset it below. The picture has the game's "
     "shape (Aspect Ratio); each button keeps its distance from the nearer side, so the layout also fits a screen of another "
     "shape. Hidden buttons are left out.",
     "拖曳按鈕即可移動。點一下選取按鈕後，可在下方調整大小或重設。預覽的形狀與遊戲畫面相同（畫面比例）；"
     "每個按鈕會保持與較近一側的距離，換成其他形狀的螢幕也能用。隱藏的按鈕不會顯示在這裡。"},
    {"Stick area in races", "比賽中的搖桿區"},
    {"Touch a button to choose it.", "點一下按鈕即可選取。"},
    {"%s size", "%s 大小"},
    {"Reset this button", "重設這個按鈕"},
    {"Reset all buttons", "全部重設"},
    {"Smooth motion", "流暢動態"},
    {"In races on a display faster than 60 Hz, shows extra in-between pictures made from two game frames, so motion "
     "looks smoother. The game still runs at 60 fps; the picture is about a frame later and the GPU works harder. "
     "Does nothing on a 60 Hz display, or with Vulkan and Vertical sync on.",
     "在更新率高於 60 Hz 的螢幕上比賽時，用前後兩格遊戲畫面做出中間的畫面插進去，讓動作看起來更流暢。"
     "遊戲本身仍是 60 fps；畫面會晚大約一格，GPU 負擔也會變重。60 Hz 的螢幕上，或用 Vulkan 並開著垂直同步時沒有作用。"},
    {"Anisotropic filtering", "異向性過濾"},
    {"Keeps the road and walls sharp where they stretch into the distance. Off keeps the game's own look; "
     "higher values cost a little more GPU time.",
     "讓延伸到遠方的路面和牆面保持清楚。關閉時維持遊戲原本的樣子；數值越高，GPU 負擔稍微增加。"},
    {"Off", "關閉"},
    {"Shadow resolution", "陰影解析度"},
    {"Draws shadows in more detail. Follow Render Size keeps the shadows as they are; 2x and 4x are sharper "
     "at any Render Size and cost GPU time.",
     "以更多細節繪製陰影。「跟隨渲染尺寸」維持原本的陰影；2x 和 4x 在任何渲染尺寸下都更清楚，但會增加 GPU 負擔。"},
    {"Follow Render Size", "跟隨渲染尺寸"},
    {"Motion blur", "動態模糊"},
    {"The streaks around the edges of the screen at high speed. Turn it off for a clearer picture.",
     "高速時畫面周圍出現的放射狀模糊。關閉後畫面比較清楚。"},
    {"Screenshots", "截圖"},
    {"Saves the game's picture at its Render Size, without the touch controls, the frame-rate counter or "
     "notifications drawn over it. Taking one doesn't slow the game down.",
     "以渲染尺寸儲存遊戲畫面，不含觸控按鈕、幀率顯示和疊在上面的通知。截圖不會讓遊戲變慢。"},
    {"Screenshot key", "截圖按鍵"},
    {"Press it during the game to save a screenshot.", "在遊戲中按下就會存一張截圖。"},
    {"That key is already used by a player's controls.", "這個鍵已經是玩家的操作按鍵。"},
    {"Controller's Share button", "手把的分享鍵"},
    {"An Xbox Series controller's Share button, a Switch controller's Capture button or a PlayStation 5 "
     "controller's microphone button also takes one. On Steam Deck, Steam's own screenshot (STEAM + R1) works too.",
     "Xbox Series 手把的分享鍵、Switch 手把的擷取鍵或 PlayStation 5 手把的麥克風鍵也能截圖。在 Steam Deck 上，Steam 自己的截圖（STEAM + R1）也可以用。"},
    {"Screenshot format", "截圖格式"},
    {"PNG keeps every pixel exactly; JPEG files are smaller.", "PNG 完整保留每個像素；JPEG 檔案比較小。"},
    {"Screenshot folder", "截圖資料夾"},
    {"Where screenshots are saved. Empty uses Free Riders Recompiled in your Pictures folder.",
     "截圖存放的位置。留空會存到「圖片」資料夾裡的 Free Riders Recompiled。"},
    {"Photo mode", "拍照模式"},
    {"While a one-player race is paused, F9 opens a free camera with the HUD and the pause menu hidden. Move "
     "with the left stick or W A S D, look with the right stick or I J K L; Start or Enter saves a screenshot, "
     "B or Esc goes back to the pause menu.",
     "單人比賽暫停時，按 F9 進入自由視角，HUD 和暫停選單會隱藏。用左搖桿或 W A S D 移動、右搖桿或 I J K L "
     "轉動視角；按 Start 或 Enter 存一張截圖，按 B 或 Esc 回到暫停選單。"},
    {"F9 is one of a player's controls, so photo mode stays off. Choose another key for that control to use it.",
     "F9 是玩家的操作按鍵，所以拍照模式不會開啟。把那個操作改成別的鍵就能使用。"},
    {"F9 opens photo mode, so it can't also take screenshots.", "F9 用來開啟拍照模式，不能同時當截圖按鍵。"},
    {"F9 opens photo mode. Turn photo mode off in Screenshots to use it for a control.",
     "F9 用來開啟拍照模式。要把它當操作按鍵，請先在「截圖」關閉拍照模式。"},
    {"Pad swimming", "手把游泳"},
    {"How holding X swims in the water. No Kinect Patch style: a stroke as X goes down, then faster the longer you "
     "hold it. Original: full speed for as long as X is held.",
     "在水中按住 X 怎麼游。No Kinect Patch 方式：按下時划一下，按越久划得越快。原本的方式：按住 X 就一直全速游。"},
    {"No Kinect Patch style", "No Kinect Patch 方式"},
    {"Original (hold X for full speed)", "原本的方式（按住 X 全速）"},
}};

int language = 0;
const char* tr(Text text) { return texts[text][language]; }

// Texts from elsewhere the fonts must draw too: the game's achievement names
// in a locale beyond Latin (Japanese), set before the fonts are built.
std::vector<std::string> font_extra_text;

// Every text the launcher may show in either language: the table above and
// the Test options' own (test_options.h), for the fonts' glyphs.
template <class Visit>
void for_each_text(Visit visit) {
    for (const auto& text : texts) { visit(text[0]); visit(text[1]); }
    for (const auto& text : font_extra_text) visit(text.c_str());
    for (const auto& group : sfr::test_group_names) { visit(group[0]); visit(group[1]); }
    // The Controls page's list of moves (control_prompts.h).
    const sfr::InputBindings bindings = sfr::default_bindings(0);
    for (size_t index = 0; index < sfr::prompts::action_count; ++index) {
        const auto action = sfr::prompts::Action(index);
        for (int language = 0; language < 2; ++language) {
            visit(sfr::prompts::action_name(action, language));
            for (const auto glyphs : {sfr::prompts::Glyphs::xbox, sfr::prompts::Glyphs::playstation,
                                      sfr::prompts::Glyphs::keyboard, sfr::prompts::Glyphs::touch}) {
                const std::string text = sfr::prompts::prompt_text(action, glyphs, bindings, language);
                visit(text.c_str());
            }
        }
    }
    for (const auto& option : sfr::test_options()) {
        for (int i = 0; i < 2; ++i) { visit(option.label[i]); visit(option.hint[i]); }
        for (const auto& choice : option.choices) { visit(choice.label[0]); visit(choice.label[1]); }
    }
}

// A paragraph broken into lines that fit width (pixels, from the cursor)
// the way Chinese is set: ImGui on its own breaks only at spaces, which
// sends a Chinese sentence after a Latin word onto a line of its own
// (text_wrap.h).
std::string wrapped(const char* text, float width) {
    return sfr::wrap_text(text, (std::max)(width, 1.0f),
                          [](const char* first, const char* last) { return ImGui::CalcTextSize(first, last).x; });
}
// The room left before a wrap position given as PushTextWrapPos takes it.
float room_to(float wrap_x) { return wrap_x - ImGui::GetCursorPosX(); }
float room() { return ImGui::GetContentRegionAvail().x; }

// Whether a loaded font has Chinese glyphs (a Linux desktop may have none).
bool chinese_available = true;

// The launcher's language setting: "auto" follows the system; Chinese only
// with a font for it.
void apply_language(const std::string& setting) {
    language = setting == "en" ? 0 : setting == "zh-TW" ? 1 : sfr::launcher::ui_language();
    if (!chinese_available) language = 0;
}
constexpr std::array<std::pair<const char*, Text>, 3> languages{{
    {"auto", LanguageSystem}, {"en", LanguageEnglish}, {"zh-TW", LanguageChinese}}};
// A language's name in the chooser. Without a font for Chinese its own
// name would be boxes: it is then written in Latin letters (and greyed out).
const char* language_name(std::string_view code, Text name) {
    if (!chinese_available && code == "zh-TW") return "Traditional Chinese";
    return tr(name);
}

// A disc image or folder dropped on the window (or the launcher started
// with one) becomes the install source.
std::optional<std::filesystem::path> dropped;
// The window's close button, answered by the launcher between frames.
bool close_clicked = false;

#ifdef _WIN32
// ---------------------------------------------------------------- D3D11
ID3D11Device* device = nullptr;
ID3D11DeviceContext* context = nullptr;
IDXGISwapChain* swap_chain = nullptr;
ID3D11RenderTargetView* target = nullptr;

bool create_device(HWND window) {
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL level{};
    HRESULT result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
                                                   D3D11_SDK_VERSION, &desc, &swap_chain, &device, &level, &context);
    if (FAILED(result))
        result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2,
                                               D3D11_SDK_VERSION, &desc, &swap_chain, &device, &level, &context);
    if (FAILED(result)) return false;
    ID3D11Texture2D* back = nullptr;
    swap_chain->GetBuffer(0, IID_PPV_ARGS(&back));
    device->CreateRenderTargetView(back, nullptr, &target);
    back->Release();
    return true;
}

// The back buffer as a 32-bit BMP (SFR_LAUNCHER_SHOTS, a test aid).
void save_back_buffer(const std::string& file) {
    ID3D11Texture2D* back = nullptr;
    if (FAILED(swap_chain->GetBuffer(0, IID_PPV_ARGS(&back)))) return;
    D3D11_TEXTURE2D_DESC desc{};
    back->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    if (SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging))) {
        context->CopyResource(staging, back);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
            const uint32_t width = desc.Width, height = desc.Height, row = width * 4;
            BITMAPFILEHEADER head{};
            BITMAPINFOHEADER info{};
            info.biSize = sizeof(info);
            info.biWidth = LONG(width);
            info.biHeight = -LONG(height);  // top row first
            info.biPlanes = 1;
            info.biBitCount = 32;
            head.bfType = 0x4D42;
            head.bfOffBits = sizeof(head) + sizeof(info);
            head.bfSize = head.bfOffBits + row * height;
            if (FILE* out = std::fopen(file.c_str(), "wb")) {
                std::fwrite(&head, sizeof(head), 1, out);
                std::fwrite(&info, sizeof(info), 1, out);
                std::vector<uint8_t> line(row);
                for (uint32_t y = 0; y < height; ++y) {
                    const auto* source = static_cast<const uint8_t*>(mapped.pData) + size_t(y) * mapped.RowPitch;
                    for (uint32_t x = 0; x < width; ++x) {  // RGBA to BGRA
                        line[x * 4] = source[x * 4 + 2];
                        line[x * 4 + 1] = source[x * 4 + 1];
                        line[x * 4 + 2] = source[x * 4];
                        line[x * 4 + 3] = 255;
                    }
                    std::fwrite(line.data(), 1, row, out);
                }
                std::fclose(out);
            }
            context->Unmap(staging, 0);
        }
        staging->Release();
    }
    back->Release();
}

void destroy_device() {
    if (target) target->Release();
    if (swap_chain) swap_chain->Release();
    if (context) context->Release();
    if (device) device->Release();
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (ImGui_ImplWin32_WndProcHandler(window, message, wparam, lparam)) return 1;
    if (message == WM_DROPFILES) {
        const auto drop = reinterpret_cast<HDROP>(wparam);
        std::wstring name(DragQueryFileW(drop, 0, nullptr, 0) + 1, L'\0');
        if (DragQueryFileW(drop, 0, name.data(), UINT(name.size()))) {
            name.resize(name.size() - 1);
            dropped = std::filesystem::path(name);
        }
        DragFinish(drop);
        return 0;
    }
    if (message == WM_SYSCOMMAND && (wparam & 0xFFF0) == SC_KEYMENU) return 0;  // Alt alone opens no menu
    if (message == WM_CLOSE) { close_clicked = true; return 0; }
    if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(window, message, wparam, lparam);
}

// The icon, drawn by render_icon, as a Windows icon of the given size.
HICON make_icon(int size) {
    const auto pixels = sfr::render_icon(size);
    BITMAPV5HEADER header{};
    header.bV5Size = sizeof(header);
    header.bV5Width = size;
    header.bV5Height = -size;  // top row first
    header.bV5Planes = 1;
    header.bV5BitCount = 32;
    header.bV5Compression = BI_BITFIELDS;
    header.bV5RedMask = 0x00FF0000;
    header.bV5GreenMask = 0x0000FF00;
    header.bV5BlueMask = 0x000000FF;
    header.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP colour = CreateDIBSection(screen, reinterpret_cast<BITMAPINFO*>(&header), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!colour) return nullptr;
    std::memcpy(bits, pixels.data(), pixels.size() * sizeof(uint32_t));
    const std::vector<uint8_t> empty_mask(size_t((size + 15) / 16 * 2) * size_t(size));
    HBITMAP mask = CreateBitmap(size, size, 1, 1, empty_mask.data());
    ICONINFO info{TRUE, 0, 0, mask, colour};
    HICON icon = CreateIconIndirect(&info);
    DeleteObject(colour);
    DeleteObject(mask);
    return icon;
}

#endif

// ---------------------------------------------------------------- pictures
// An RGBA picture (top row first) as a texture ImGui draws; 0 if none could
// be made. Kept until release_texture.
#ifdef _WIN32
ImTextureID make_texture(const uint8_t* rgba, int width, int height) {
    if (!device || width <= 0 || height <= 0) return 0;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = UINT(width);
    desc.Height = UINT(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA data{rgba, UINT(width * 4), 0};
    ID3D11Texture2D* texture = nullptr;
    if (FAILED(device->CreateTexture2D(&desc, &data, &texture))) return 0;
    ID3D11ShaderResourceView* view = nullptr;
    device->CreateShaderResourceView(texture, nullptr, &view);
    texture->Release();
    return ImTextureID(intptr_t(view));
}
void release_texture(ImTextureID texture) {
    if (texture) reinterpret_cast<ID3D11ShaderResourceView*>(intptr_t(texture))->Release();
}
#else
SDL_Renderer* picture_renderer = nullptr;  // the launcher's, once it draws text
ImTextureID make_texture(const uint8_t* rgba, int width, int height) {
    if (!picture_renderer || width <= 0 || height <= 0) return 0;
    SDL_Texture* texture = SDL_CreateTexture(picture_renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, width, height);
    if (!texture) return 0;
    SDL_UpdateTexture(texture, nullptr, rgba, width * 4);
    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(texture, SDL_ScaleModeLinear);
    return ImTextureID(intptr_t(texture));
}
void release_texture(ImTextureID texture) {
    if (texture) SDL_DestroyTexture(reinterpret_cast<SDL_Texture*>(intptr_t(texture)));
}
#endif

// ---------------------------------------------------------------- files
std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

// The last lines of the log (it ends with the reason the game stopped).
std::vector<std::string> log_tail(const fs::path& log, size_t count) {
    std::ifstream in(log, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const std::streamoff size = in.tellg();
    const std::streamoff start = (std::max)(std::streamoff(0), size - 16384);
    in.seekg(start);
    std::string text(size_t(size - start), '\0');
    in.read(text.data(), std::streamsize(text.size()));
    std::vector<std::string> lines;
    size_t begin = 0;
    while (begin < text.size()) {
        size_t end = text.find('\n', begin);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(begin, end - begin);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() > 220) line = line.substr(0, 220) + "...";
        if (!line.empty()) lines.push_back(std::move(line));
        begin = end + 1;
    }
    if (start > 0 && !lines.empty()) lines.erase(lines.begin());  // cut mid-line
    if (lines.size() > count) lines.erase(lines.begin(), lines.end() - std::ptrdiff_t(count));
    return lines;
}

// ---------------------------------------------------------------- look
struct Fonts {
    ImFont* body = nullptr; ImFont* title = nullptr; ImFont* heading = nullptr; ImFont* tiny = nullptr;
    sfr::launcher::FontSet set = sfr::launcher::FontSet::system;
};

// Logged where the platform has a log (SDL_Log; the Windows launcher has none).
template <typename... Args>
void log_line(const char* format, Args... args) {
#ifdef _WIN32
    (void)format;
    ((void)args, ...);
#else
    SDL_Log(format, args...);
#endif
}

// The launcher's fonts, from the best set (FontSet) that builds and whose
// atlas fits a max_width x max_height texture (0: no limit). Issue #232: a
// font file ImGui could not read left a 0 x 0 atlas, and ImGui crashed.
Fonts load_fonts(float scale, int max_width = 0, int max_height = 0,
                 sfr::launcher::FontSet from = sfr::launcher::FontSet::system) {
    using sfr::launcher::FontSet;
    ImGuiIO& io = ImGui::GetIO();
    // Only the glyphs the launcher shows (and ASCII for paths), so the
    // Chinese font does not fill a huge atlas.
    static ImVector<ImWchar> ranges;
    if (ranges.empty()) {
        ImFontGlyphRangesBuilder builder;
        builder.AddRanges(io.Fonts->GetGlyphRangesDefault());
        for_each_text([&](const char* text) { builder.AddText(text); });
        builder.AddText("%0123456789x\xE2\x97\x8F\xE2\x97\x8B");  // and the status dots
        builder.BuildRanges(&ranges);
    }

    const sfr::launcher::FontFiles files = sfr::launcher::font_files();
    // The first file ImGui can read: a face it cannot (CFF2 outlines, as in
    // Fedora's NotoSansCJK-VF.ttc) stops the whole atlas, so it is passed over.
    std::map<fs::path, bool> readable;
    const auto first = [&readable](const std::vector<fs::path>& candidates) -> fs::path {
        std::error_code error;
        for (const auto& path : candidates) {
            if (!fs::is_regular_file(path, error)) continue;
            auto known = readable.find(path);
            if (known == readable.end()) {
                known = readable.emplace(path, sfr::launcher::font_file_loadable(path)).first;
                if (!known->second) log_line("launcher font %s: ImGui cannot read it, skipped", utf8(path).c_str());
            }
            if (known->second) return path;
        }
        return {};
    };
    const auto build = [&](FontSet set, int desired_width) -> Fonts {
        io.Fonts->Clear();
        io.Fonts->TexDesiredWidth = desired_width;
        const auto load = [&](const std::vector<fs::path>& latin, const std::vector<fs::path>& chinese, float size) -> ImFont* {
            ImFont* font = nullptr;
            if (set != FontSet::builtin) {
                if (const fs::path path = first(latin); !path.empty()) {
                    font = io.Fonts->AddFontFromFileTTF(utf8(path).c_str(), size * scale, nullptr, ranges.Data);
#ifdef SFR_IOS
                    SDL_Log("launcher font %s: %s", utf8(path).c_str(), font ? "loaded" : "not loaded");
#endif
                }
            }
            if (!font) {
                ImFontConfig config;
                config.SizePixels = size * scale;
                font = io.Fonts->AddFontDefault(&config);
            }
            if (set != FontSet::system) return font;
            if (const fs::path path = first(chinese); !path.empty()) {
                ImFontConfig merge;
                merge.MergeMode = true;
                io.Fonts->AddFontFromFileTTF(utf8(path).c_str(), size * scale, &merge, ranges.Data);
                if (size == 19.0f) log_line("launcher Chinese font %s", utf8(path).c_str());
            }
            return font;
        };
        Fonts fonts;
        fonts.set = set;
        fonts.body = load(files.body, files.chinese, 19.0f);
        fonts.heading = load(files.heading, files.chinese_bold, 23.0f);
        fonts.title = load(files.title, {}, 36.0f);
        fonts.tiny = load(files.heading, files.chinese_bold, 15.0f);
#if defined(__ANDROID__) || defined(SFR_IOS)
        // The characters beyond Latin (Chinese, the status dots) come from
        // the system's own text renderer (launcher_platform.h).
        std::vector<unsigned int> wide;
        if (set == FontSet::system)
            for_each_text([&](const char* at) {
                while (*at) {
                    unsigned int codepoint = 0;
                    at += ImTextCharFromUtf8(&codepoint, at, nullptr);
                    if (codepoint >= 0x2000 && std::find(wide.begin(), wide.end(), codepoint) == wide.end()) wide.push_back(codepoint);
                }
            });
        for (unsigned int codepoint : {0x25CFu, 0x25CBu})
            if (std::find(wide.begin(), wide.end(), codepoint) == wide.end()) wide.push_back(codepoint);
        sfr::launcher::add_system_glyphs(fonts.body, 19.0f * scale, false, wide);
        sfr::launcher::add_system_glyphs(fonts.heading, 23.0f * scale, true, wide);
        sfr::launcher::add_system_glyphs(fonts.tiny, 15.0f * scale, true, wide);
        sfr::launcher::draw_system_glyphs();
#endif
        // Built now so the Chinese glyphs can be checked for.
        if (!io.Fonts->IsBuilt()) io.Fonts->Build();
        return fonts;
    };
    const auto fits = [&] {
        return io.Fonts->IsBuilt() && sfr::launcher::atlas_fits(io.Fonts->TexWidth, io.Fonts->TexHeight, max_width, max_height);
    };
    Fonts fonts;
    for (int set = int(from); set < sfr::launcher::font_set_count; ++set) {
        fonts = build(FontSet(set), 0);
        // Too tall for the renderer: as wide as it allows, so less tall.
        if (io.Fonts->IsBuilt() && !fits() && max_width > io.Fonts->TexWidth) fonts = build(FontSet(set), max_width);
        if (fits()) break;
        log_line("launcher fonts %s: atlas %dx%d %s, renderer limit %dx%d", sfr::launcher::font_set_name(FontSet(set)),
                 io.Fonts->TexWidth, io.Fonts->TexHeight, io.Fonts->IsBuilt() ? "too large" : "did not build", max_width,
                 max_height);
    }
    chinese_available = fonts.body && io.Fonts->IsBuilt() && fonts.body->FindGlyphNoFallback(0x4E2D) != nullptr;  // 中
    return fonts;
}

constexpr ImVec4 accent{0.16f, 0.52f, 1.00f, 1.0f};
constexpr ImVec4 accent_bright{0.40f, 0.72f, 1.00f, 1.0f};
constexpr ImVec4 cyan{0.35f, 0.92f, 1.00f, 1.0f};
constexpr ImVec4 dim_text{0.66f, 0.72f, 0.84f, 1.0f};
constexpr ImVec4 warning_text{1.0f, 0.55f, 0.45f, 1.0f};

constexpr float scrollbar_size = 12;  // at scale 1, for a mouse

void apply_style(float scale) {
    ImGuiStyle& style = ImGui::GetStyle();
    ImGui::StyleColorsDark(&style);
    style.WindowRounding = 0;
    style.ChildRounding = 14;
    style.FrameRounding = 9;
    style.PopupRounding = 12;
    style.GrabRounding = 9;
    style.ScrollbarRounding = 9;
    style.FramePadding = ImVec2(14, 8);
    style.ItemSpacing = ImVec2(12, 10);
    style.WindowPadding = ImVec2(0, 0);
    style.ScrollbarSize = scrollbar_size;
    style.WindowBorderSize = 0;
    style.ChildBorderSize = 1;
    style.PopupBorderSize = 1;
    auto* c = style.Colors;
    c[ImGuiCol_Text] = ImVec4(0.95f, 0.97f, 1.0f, 1.0f);
    c[ImGuiCol_TextDisabled] = dim_text;
    c[ImGuiCol_ChildBg] = ImVec4(0.04f, 0.07f, 0.16f, 0.72f);
    c[ImGuiCol_PopupBg] = ImVec4(0.05f, 0.08f, 0.18f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(0.45f, 0.62f, 1.0f, 0.18f);
    c[ImGuiCol_FrameBg] = ImVec4(0.12f, 0.17f, 0.32f, 0.85f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.17f, 0.25f, 0.46f, 0.95f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.20f, 0.30f, 0.55f, 1.0f);
    c[ImGuiCol_Button] = ImVec4(0.14f, 0.20f, 0.38f, 0.9f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.20f, 0.30f, 0.56f, 1.0f);
    c[ImGuiCol_ButtonActive] = accent;
    c[ImGuiCol_Header] = ImVec4(0.16f, 0.52f, 1.0f, 0.30f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.16f, 0.52f, 1.0f, 0.42f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.16f, 0.52f, 1.0f, 0.55f);
    c[ImGuiCol_SliderGrab] = accent_bright;
    c[ImGuiCol_SliderGrabActive] = ImVec4(1, 1, 1, 1);
    c[ImGuiCol_CheckMark] = accent_bright;
    // Focus is shown by our own glow and row highlights.
    c[ImGuiCol_NavCursor] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.0f, 0.02f, 0.08f, 0.62f);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    style.ScaleAllSizes(scale);
}

// Fingers (issue #186). The phones and tablets, or a PC whose last pointer
// input was a touch screen: there the scrollbars are made for a finger.
bool touch_screen_ui() {
#if defined(__ANDROID__) || defined(SFR_IOS)
    return true;
#else
    return ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen;
#endif
}

void apply_touch_scrollbars(float scale, bool touch) {
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScrollbarSize = std::round(scrollbar_size * scale * (touch ? 2.5f : 1.0f));
    style.GrabMinSize = std::round(ImGuiStyle().GrabMinSize * scale * (touch ? 2.0f : 1.0f));
}

// A finger dragged up or down over a page scrolls it, as on a phone, and the
// page coasts on after a fling. A short press stays a tap on whatever is under
// it; a slider, a text field or a scrollbar being held keeps the finger. The
// mouse is left as it was. Runs after the frame's widgets (the scroll applies
// from the next frame).
void touch_drag_scroll(float scale) {
    static sfr::TouchScroll touch;
    static ImGuiID target_id = 0;
    ImGuiContext& g = *GImGui;
    const ImGuiIO& io = g.IO;
    touch.set_threshold(10 * scale);
    const bool down = io.MouseSource == ImGuiMouseSource_TouchScreen && io.MouseDown[0];
    if (down && io.MouseClicked[0]) {
        // The page under the finger: the nearest window that scrolls, from
        // the one touched out through the children it sits in.
        target_id = 0;
        for (ImGuiWindow* w = g.HoveredWindow; w; w = (w->Flags & ImGuiWindowFlags_ChildWindow) ? w->ParentWindow : nullptr)
            if (w->ScrollMax.y > 0) { target_id = w->ID; break; }
    }
    ImGuiWindow* target = target_id ? ImGui::FindWindowByID(target_id) : nullptr;
    bool may_drag = target != nullptr;
    if (may_drag && g.ActiveId != 0) {
        // Sliders and text fields take the arrows while held: they are
        // dragged, not scrolled. So is a scrollbar. (A press on a window's
        // empty space holds its move ID, which takes every key: that one is
        // a page being dragged.)
        const bool window_press = g.ActiveIdWindow && g.ActiveId == g.ActiveIdWindow->MoveId;
        if (g.ActiveIdUsingNavDirMask != 0 && !window_press) may_drag = false;
        if (g.ActiveIdWindow && g.ActiveId == ImGui::GetWindowScrollbarID(g.ActiveIdWindow, ImGuiAxis_Y)) may_drag = false;
    }
    const sfr::TouchScroll::Step step = touch.update(down, io.MousePos.x, io.MousePos.y, io.DeltaTime, may_drag);
    // A drag, not a tap: the button pressed at the start must not fire on release.
    if (step.started) ImGui::ClearActiveID();
    if (!target) {
        touch.stop();
        return;
    }
    if (step.scroll != 0) {
        const float next = target->Scroll.y + step.scroll;
        ImGui::SetScrollY(target, std::clamp(next, 0.0f, target->ScrollMax.y));
        if (next <= 0 || next >= target->ScrollMax.y) touch.stop();  // the end: no coasting past it
    }
}

// Once a frame, after the widgets: the touch scrolling and scrollbar size.
void touch_input_frame(float scale) {
    apply_touch_scrollbars(scale, touch_screen_ui());
    touch_drag_scroll(scale);
}

#if defined(__ANDROID__) || defined(SFR_IOS)
// The phones' keyboard comes only when SDL is asked for it (issue #356: the
// desktops take text all the time, and the boxes never asked). Called after
// ImGui::Render, when the frame has placed the text cursor; SDL's rectangle
// is what the system keeps clear of the keyboard, measured from the window's
// origin in its own units.
void follow_text_input(ImVec2 origin, float units_per_point) {
    static bool asked = false;
    const bool typing = ImGui::GetIO().WantTextInput && ImGui::GetActiveID() != 0;
    const auto step = sfr::launcher::keyboard_step(typing, asked, SDL_IsTextInputActive(),
                                                   ImGui::IsMouseReleased(ImGuiMouseButton_Left));
    if (const ImGuiPlatformImeData& text = ImGui::GetCurrentContext()->PlatformImeData; typing && text.WantVisible) {
        const SDL_Rect place{int((text.InputPos.x + origin.x) / units_per_point),
                             int((text.InputPos.y + origin.y) / units_per_point), 1,
                             int(std::ceil(text.InputLineHeight / units_per_point))};
        SDL_SetTextInputRect(&place);
    }
    switch (step) {
    case sfr::launcher::KeyboardStep::open:
        SDL_StartTextInput();
        asked = true;
        break;
    case sfr::launcher::KeyboardStep::close:
        SDL_StopTextInput();
        asked = false;
        break;
    case sfr::launcher::KeyboardStep::leave_box:
        ImGui::ClearActiveID();
        asked = false;
        break;
    case sfr::launcher::KeyboardStep::stay:
        break;
    }
}
#endif

float approach(float value, float target, float rate) {
    return value + (target - value) * (std::min)(1.0f, ImGui::GetIO().DeltaTime * rate);
}

float ease_out(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

ImU32 color(ImVec4 c, float alpha) { return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, c.w * alpha)); }

// How far the backdrop and the bars reach past the layout's edges: on iOS
// the layout keeps to the safe area, and these fill the screen round it.
ImVec4 screen_bleed{0, 0, 0, 0};  // left, top, right, bottom

// Our own backdrop: a deep blue gradient, light streaks racing past, and
// wide rings turning slowly on the right.
void draw_backdrop(ImDrawList* draw, ImVec2 size, float time, float scale) {
    const float left = -screen_bleed.x, right = size.x + screen_bleed.z;
    draw->AddRectFilledMultiColor(ImVec2(left, -screen_bleed.y), ImVec2(right, size.y + screen_bleed.w), IM_COL32(9, 22, 64, 255), IM_COL32(28, 14, 70, 255),
                                  IM_COL32(4, 8, 22, 255), IM_COL32(3, 12, 34, 255));
    for (int i = 0; i < 3; ++i) {
        const float radius = (260.0f + 120.0f * i) * scale;
        const ImVec2 centre(size.x * 0.86f + std::sin(time * 0.15f + i) * 18 * scale,
                            size.y * 0.42f + std::cos(time * 0.12f + i * 2) * 14 * scale);
        draw->AddCircle(centre, radius, IM_COL32(90, 170, 255, 16 - i * 4), 96, (10.0f - i * 3) * scale);
        // A brighter arc sweeping round each ring.
        const float start = time * (0.35f - 0.1f * i) + i * 2.1f;
        draw->PathArcTo(centre, radius, start, start + 0.9f, 32);
        draw->PathStroke(IM_COL32(120, 210, 255, 34 - i * 8), 0, (3.0f - i * 0.7f) * scale);
    }
    // A wide band across the lower half, tilted like a track.
    const float band_y = size.y * 0.70f;
    draw->AddQuadFilled(ImVec2(left, band_y + 70 * scale), ImVec2(right, band_y - 150 * scale),
                        ImVec2(right, band_y - 60 * scale), ImVec2(left, band_y + 160 * scale), IM_COL32(40, 110, 255, 26));
    draw->AddQuadFilled(ImVec2(left, band_y + 172 * scale), ImVec2(right, band_y - 48 * scale),
                        ImVec2(right, band_y - 42 * scale), ImVec2(left, band_y + 178 * scale), IM_COL32(120, 190, 255, 60));
    for (int i = 0; i < 48; ++i) {
        // Fixed pseudo-random lane, length and speed per streak.
        const uint32_t seed = uint32_t(i) * 2654435761u;
        const float lane = float(seed % 1000) / 1000.0f;
        const float length = (80.0f + float((seed >> 10) % 260)) * scale;
        const float speed = (260.0f + float((seed >> 20) % 900)) * scale;
        const float span = size.x + length * 2;
        const float x = size.x + length - std::fmod(time * speed + float(seed % 7919), span);
        const float y = lane * size.y;
        const float thick = (1.0f + float((seed >> 6) % 3)) * scale;
        const int alpha = 10 + int((seed >> 14) % 38);
        const float slant = -length * 0.18f;
        draw->AddQuadFilled(ImVec2(x, y), ImVec2(x + length, y + slant), ImVec2(x + length, y + slant + thick),
                            ImVec2(x, y + thick), IM_COL32(170, 210, 255, alpha));
    }
}

// A glow that breathes around a focused control.
void focus_glow(ImVec2 min, ImVec2 max, float rounding, float strength, float scale) {
    if (strength <= 0.01f) return;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float pulse = 0.75f + 0.25f * std::sin(float(ImGui::GetTime()) * 5.0f);
    for (int ring = 3; ring >= 1; --ring) {
        const float grow = ring * 2.5f * scale;
        draw->AddRect(ImVec2(min.x - grow, min.y - grow), ImVec2(max.x + grow, max.y + grow),
                      color(cyan, strength * pulse * (0.28f - ring * 0.07f)), rounding + grow, 0, 2.0f * scale);
    }
    draw->AddRect(min, max, color(cyan, strength * pulse), rounding, 0, 2.0f * scale);
}

// Puts the keyboard and pad focus on the next item, with the cursor shown
// (Enter or A then acts at once) and no remembered column from earlier
// moves, so Up and Down go to what is straight above or below.
void focus_next() {
    ImGui::SetKeyboardFocusHere();
    ImGui::SetNavCursorVisible(true);
    ImGuiWindow* window = ImGui::GetCurrentWindow()->RootWindowForNav;
    window->NavPreferredScoringPosRel[0] = window->NavPreferredScoringPosRel[1] = ImVec2(FLT_MAX, FLT_MAX);
}

bool nav_visible() { return GImGui->NavCursorVisible; }

bool item_disabled() { return (GImGui->LastItemData.ItemFlags & ImGuiItemFlags_Disabled) != 0; }

// How strongly the last item shows focus, eased per item.
float focus_amount(bool on) {
    float& amount = *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetItemID() ^ 0x5A17u, 0.0f);
    amount = approach(amount, on ? 1.0f : 0.0f, 14.0f);
    return amount;
}

sfr::UiSounds* sounds = nullptr;
// The width of the settings panel's content, which lives in the main
// window (so keyboard and pad navigation reach it) rather than a child.
float content_width = 600.0f;
// Set when LB/RB changes the settings category: the new category's first
// control takes the focus.
bool focus_first_control = false;
void play(sfr::UiSound sound) { if (sounds) sounds->play(sound); }

// An on/off switch that slides; keyboard and pad focus it like a button.
bool toggle(const char* id, bool* value) {
    const float height = ImGui::GetFrameHeight(), width = height * 1.9f;
    const ImVec2 position = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(width, height), ImGuiButtonFlags_EnableNav);
    if (pressed) {
        *value = !*value;
        play(*value ? sfr::UiSound::toggle_on : sfr::UiSound::toggle_off);
    }
    float& knob = *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetItemID(), *value ? 1.0f : 0.0f);
    knob = approach(knob, *value ? 1.0f : 0.0f, 16.0f);
    const ImVec4 off = ImGui::GetStyle().Colors[ImGuiCol_FrameBg];
    const ImVec4 track(off.x + (accent.x - off.x) * knob, off.y + (accent.y - off.y) * knob,
                       off.z + (accent.z - off.z) * knob, 1.0f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(position, ImVec2(position.x + width, position.y + height), ImGui::GetColorU32(track), height * 0.5f);
    if (ImGui::IsItemHovered())
        draw->AddRect(position, ImVec2(position.x + width, position.y + height), IM_COL32(255, 255, 255, 70), height * 0.5f);
    const float radius = height * 0.5f - 3.0f * ImGui::GetStyle().FramePadding.y / 8.0f;
    const ImVec2 knob_at(position.x + height * 0.5f + (width - height) * knob, position.y + height * 0.5f);
    draw->AddCircleFilled(ImVec2(knob_at.x, knob_at.y + 1.5f), radius, IM_COL32(0, 0, 0, 60));
    draw->AddCircleFilled(knob_at, radius, IM_COL32(255, 255, 255, 255));
    return pressed;
}

// A focused slider moves with left and right (pad or keyboard), a step at
// a time, without first being activated with A as ImGui otherwise asks.
bool slider_steps(int* value, int low, int high, int step) {
    if (!ImGui::IsItemFocused() || ImGui::IsItemActive()) return false;
    int delta = 0;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, true) || ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true)) delta -= step;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, true) || ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) delta += step;
    const int next = std::clamp(*value + delta, low, high);
    if (next == *value) return false;
    *value = next;
    return true;
}

// One setting: its name on the left, the control on the right, an
// explanation under it. The row lights up while its control has focus.
template<class Control>
void setting_row(const char* label, const char* hint, float control_width, float scale, Control control) {
    ImGui::PushID(label);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->ChannelsSplit(2);
    draw->ChannelsSetCurrent(1);
    const float width = content_width;
    const ImVec2 row_min = ImGui::GetCursorScreenPos();
    const float start_y = ImGui::GetCursorPosY();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(width - control_width);
    ImGui::SetCursorPosY(start_y);
    if (focus_first_control) {
        focus_next();
        focus_first_control = false;
    }
    control();
    const bool focused = ImGui::IsItemFocused() && nav_visible();
    const float lit = focus_amount(focused);
    if (hint) {
        ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
        const float wrap_x = ImGui::GetCursorPosX() + width - control_width - ImGui::GetStyle().ItemSpacing.x * 2;
        ImGui::PushTextWrapPos(wrap_x);
        ImGui::TextUnformatted(wrapped(hint, room_to(wrap_x)).c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }
    const ImVec2 row_max(row_min.x + width, ImGui::GetCursorScreenPos().y);
    if (lit > 0.01f) {
        draw->ChannelsSetCurrent(0);
        const float pad = 10 * scale;
        const ImVec2 a(row_min.x - pad, row_min.y - pad * 0.6f), b(row_max.x + pad, row_max.y - pad * 0.2f);
        draw->AddRectFilledMultiColor(a, b, color(accent, 0.30f * lit), color(accent, 0.06f * lit),
                                      color(accent, 0.06f * lit), color(accent, 0.30f * lit));
        draw->AddRectFilled(a, ImVec2(a.x + 4 * scale, b.y), color(cyan, lit), 2 * scale);
    }
    draw->ChannelsMerge();
    ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y));
    ImGui::PopID();
}

bool big_button(const char* label, ImVec2 size, bool primary, float scale) {
    if (primary) {
        ImGui::PushStyleColor(ImGuiCol_Button, accent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, accent_bright);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.55f, 0.80f, 1.0f, 1.0f));
    }
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, size.y * 0.5f);
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleVar();
    if (primary) ImGui::PopStyleColor(3);
    const float lit = focus_amount(ImGui::IsItemFocused() && nav_visible());
    focus_glow(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), size.y * 0.5f, lit, scale);
    if (primary) {
        // A light sliding across the primary button now and then.
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        const float cycle = std::fmod(float(ImGui::GetTime()), 3.2f) / 0.9f;
        if (cycle < 1.0f && !item_disabled()) {
            const float x = a.x + (b.x - a.x + 80 * scale) * cycle - 40 * scale;
            ImDrawList* draw = ImGui::GetWindowDrawList();
            draw->PushClipRect(a, b, true);
            draw->AddQuadFilled(ImVec2(x, a.y), ImVec2(x + 26 * scale, a.y), ImVec2(x + 6 * scale, b.y), ImVec2(x - 20 * scale, b.y),
                                IM_COL32(255, 255, 255, 50));
            draw->PopClipRect();
        }
    }
    if (pressed) ::play(sfr::UiSound::confirm);
    return pressed;
}

// A smaller button with the same focus glow.
bool small_button(const char* label, float scale) {
    const bool pressed = ImGui::Button(label);
    focus_glow(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetStyle().FrameRounding,
               focus_amount(ImGui::IsItemFocused() && nav_visible()), scale);
    if (pressed) ::play(sfr::UiSound::confirm);
    return pressed;
}

// ---------------------------------------------------------------- pad
bool sony_in_use = false;

void feed_pad(const sfr::GamepadState* pad);

// SFR_LAUNCHER_NAV_TRACE=1: which item has the keyboard and pad focus, its
// window and screen rectangle, and whether the cursor shows, on stderr each
// time one changes (with SFR_LAUNCHER_INPUT_SCRIPT, to test navigation).
void trace_navigation() {
    static const bool trace = std::getenv("SFR_LAUNCHER_NAV_TRACE") != nullptr;
    if (!trace) return;
    static ImGuiID last = 0;
    static bool last_visible = false;
    ImGuiContext& g = *GImGui;
    if (g.NavId == last && g.NavCursorVisible == last_visible) return;
    last = g.NavId;
    last_visible = g.NavCursorVisible;
    ImRect r;
    if (g.NavWindow) {
        const ImVec2 o(g.NavWindow->Pos.x - g.NavWindow->Scroll.x, g.NavWindow->Pos.y - g.NavWindow->Scroll.y);
        r = ImRect(g.NavWindow->NavRectRel[0].Min.x + o.x, g.NavWindow->NavRectRel[0].Min.y + o.y,
                   g.NavWindow->NavRectRel[0].Max.x + o.x, g.NavWindow->NavRectRel[0].Max.y + o.y);
    }
    std::fprintf(stderr, "NAV frame=%d id=%08x visible=%d window=%s rect=%.0f,%.0f-%.0f,%.0f\n", ImGui::GetFrameCount(), last,
                 int(last_visible), g.NavWindow ? g.NavWindow->Name : "-", r.Min.x, r.Min.y, r.Max.x, r.Max.y);
}

// SFR_LAUNCHER_INPUT_SCRIPT="a@2+0.2,down@3,..." drives the launcher with a
// scripted controller for unattended tests, in place of any real one:
// button@seconds[+duration] (0.25 s by default), seconds counted as 60
// frames. Buttons: a b x y start back up down left right lb rb lt rt.
bool feed_script_pad() {
    static const char* script = std::getenv("SFR_LAUNCHER_INPUT_SCRIPT");
    if (!script || !*script) return false;
    namespace b = sfr::gamepad_button;
    static const std::pair<const char*, uint16_t> names[] = {
        {"a", b::a}, {"b", b::b}, {"x", b::x}, {"y", b::y}, {"start", b::start}, {"back", b::back},
        {"up", b::dpad_up}, {"down", b::dpad_down}, {"left", b::dpad_left}, {"right", b::dpad_right},
        {"lb", b::left_shoulder}, {"rb", b::right_shoulder}};
    const double seconds = ImGui::GetFrameCount() / 60.0;
    sfr::GamepadState pad{};
    for (std::string_view rest = script; !rest.empty();) {
        const size_t comma = rest.find(',');
        const std::string entry(rest.substr(0, comma));
        rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
        const size_t at = entry.find('@');
        if (at == std::string::npos) continue;
        const std::string name = entry.substr(0, at);
        const size_t plus = entry.find('+', at);
        const double start = std::atof(entry.substr(at + 1, plus == std::string::npos ? std::string::npos : plus - at - 1).c_str());
        const double duration = plus == std::string::npos ? 0.25 : std::atof(entry.substr(plus + 1).c_str());
        if (seconds < start || seconds >= start + duration) continue;
        if (name == "lt") pad.left_trigger = 255;
        else if (name == "rt") pad.right_trigger = 255;
        else for (const auto& [n, mask] : names) if (name == n) pad.buttons |= mask;
    }
    ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_HasGamepad;
    feed_pad(&pad);
    return true;
}

// PlayStation controllers are not XInput devices: feed them to ImGui's
// gamepad navigation ourselves when no XInput pad is connected.
void feed_sony_pad() {
    if (feed_script_pad()) return;
    ImGuiIO& io = ImGui::GetIO();
    if (io.BackendFlags & ImGuiBackendFlags_HasGamepad) return;
    const auto pad = sfr::sony::latest();
    if (!pad) return;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    sony_in_use = true;
    feed_pad(&*pad);
}

void feed_pad(const sfr::GamepadState* pad) {
    ImGuiIO& io = ImGui::GetIO();
    namespace b = sfr::gamepad_button;
    const auto button = [&](ImGuiKey key, uint16_t mask) { io.AddKeyEvent(key, (pad->buttons & mask) != 0); };
    button(ImGuiKey_GamepadStart, b::start);
    button(ImGuiKey_GamepadBack, b::back);
    button(ImGuiKey_GamepadFaceDown, b::a);
    button(ImGuiKey_GamepadFaceRight, b::b);
    button(ImGuiKey_GamepadFaceLeft, b::x);
    button(ImGuiKey_GamepadFaceUp, b::y);
    button(ImGuiKey_GamepadDpadLeft, b::dpad_left);
    button(ImGuiKey_GamepadDpadRight, b::dpad_right);
    button(ImGuiKey_GamepadDpadUp, b::dpad_up);
    button(ImGuiKey_GamepadDpadDown, b::dpad_down);
    button(ImGuiKey_GamepadL1, b::left_shoulder);
    button(ImGuiKey_GamepadR1, b::right_shoulder);
    button(ImGuiKey_GamepadL3, b::left_thumb);
    button(ImGuiKey_GamepadR3, b::right_thumb);
    io.AddKeyAnalogEvent(ImGuiKey_GamepadL2, pad->left_trigger > 64, float(pad->left_trigger) / 255.0f);
    io.AddKeyAnalogEvent(ImGuiKey_GamepadR2, pad->right_trigger > 64, float(pad->right_trigger) / 255.0f);
    const auto stick = [&](ImGuiKey key, float value) {
        constexpr float dead = 8000.0f;
        const float amount = std::clamp((value - dead) / (32767.0f - dead), 0.0f, 1.0f);
        io.AddKeyAnalogEvent(key, amount > 0.1f, amount);
    };
    stick(ImGuiKey_GamepadLStickLeft, -float(pad->thumb_lx));
    stick(ImGuiKey_GamepadLStickRight, float(pad->thumb_lx));
    stick(ImGuiKey_GamepadLStickUp, float(pad->thumb_ly));
    stick(ImGuiKey_GamepadLStickDown, -float(pad->thumb_ly));
}

// The Windows virtual key an ImGui key stands for. Bindings are kept in
// Windows numbering wherever they travel (input_bindings.h), so a key chosen
// here means the same key to the game on every platform.
int virtual_key_of(ImGuiKey key) {
    if (key >= ImGuiKey_A && key <= ImGuiKey_Z) return 'A' + (key - ImGuiKey_A);
    if (key >= ImGuiKey_0 && key <= ImGuiKey_9) return '0' + (key - ImGuiKey_0);
    if (key >= ImGuiKey_Keypad0 && key <= ImGuiKey_Keypad9) return 0x60 + (key - ImGuiKey_Keypad0);
    if (key >= ImGuiKey_F1 && key <= ImGuiKey_F12) return 0x70 + (key - ImGuiKey_F1);
    switch (key) {
    case ImGuiKey_Tab: return 0x09;
    case ImGuiKey_LeftArrow: return 0x25;
    case ImGuiKey_UpArrow: return 0x26;
    case ImGuiKey_RightArrow: return 0x27;
    case ImGuiKey_DownArrow: return 0x28;
    case ImGuiKey_PageUp: return 0x21;
    case ImGuiKey_PageDown: return 0x22;
    case ImGuiKey_Home: return 0x24;
    case ImGuiKey_End: return 0x23;
    case ImGuiKey_Insert: return 0x2D;
    case ImGuiKey_Delete: return 0x2E;
    case ImGuiKey_Backspace: return 0x08;
    case ImGuiKey_Space: return 0x20;
    case ImGuiKey_Enter: case ImGuiKey_KeypadEnter: return 0x0D;
    case ImGuiKey_Escape: return 0x1B;
    case ImGuiKey_LeftShift: case ImGuiKey_RightShift: return 0x10;
    case ImGuiKey_LeftCtrl: case ImGuiKey_RightCtrl: return 0x11;
    case ImGuiKey_LeftAlt: case ImGuiKey_RightAlt: return 0x12;
    case ImGuiKey_Semicolon: return 0xBA;
    case ImGuiKey_Equal: return 0xBB;
    case ImGuiKey_Comma: return 0xBC;
    case ImGuiKey_Minus: return 0xBD;
    case ImGuiKey_Period: return 0xBE;
    case ImGuiKey_Slash: return 0xBF;
    case ImGuiKey_GraveAccent: return 0xC0;
    case ImGuiKey_LeftBracket: return 0xDB;
    case ImGuiKey_Backslash: return 0xDC;
    case ImGuiKey_RightBracket: return 0xDD;
    case ImGuiKey_Apostrophe: return 0xDE;
    case ImGuiKey_KeypadMultiply: return 0x6A;
    case ImGuiKey_KeypadAdd: return 0x6B;
    case ImGuiKey_KeypadSubtract: return 0x6D;
    case ImGuiKey_KeypadDecimal: return 0x6E;
    case ImGuiKey_KeypadDivide: return 0x6F;
    default: return 0;
    }
}

// The key, or the pad control, pressed this frame -- what a player means
// when a control is waiting to be bound.
int captured_key() {
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_GamepadStart; ++key)
        if (ImGui::IsKeyPressed(ImGuiKey(key), false))
            if (const int virtual_key = virtual_key_of(ImGuiKey(key))) return virtual_key;
    return 0;
}

// Which prompts the button guide shows: the last device used.
enum class InputKind { keyboard, xbox, playstation };
enum class Prompt { confirm, back, start, tabs };

InputKind last_input(InputKind previous) {
    for (int key = ImGuiKey_GamepadStart; key <= ImGuiKey_GamepadRStickDown; ++key)
        if (ImGui::IsKeyPressed(ImGuiKey(key), false)) return sony_in_use ? InputKind::playstation : InputKind::xbox;
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_GamepadStart; ++key)
        if (ImGui::IsKeyPressed(ImGuiKey(key), false)) return InputKind::keyboard;
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return InputKind::keyboard;
    return previous;
}

// One prompt icon, drawn: pad face buttons, a menu button, or a key cap.
// Returns its width.
float draw_prompt(ImDrawList* draw, ImVec2 at, float size, InputKind kind, Prompt prompt, ImFont* font, float alpha) {
    const float r = size * 0.5f;
    const ImVec2 c(at.x + r, at.y + r);
    const ImU32 ink = IM_COL32(255, 255, 255, int(235 * alpha));
    if (prompt == Prompt::tabs) {
        // The shoulder buttons (or Q and E) as two small caps.
        const char* names[2] = {kind == InputKind::keyboard ? "Q" : kind == InputKind::xbox ? "LB" : "L1",
                                kind == InputKind::keyboard ? "E" : kind == InputKind::xbox ? "RB" : "R1"};
        float x = at.x;
        for (const char* name : names) {
            const ImVec2 text = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0, name);
            const float w = (std::max)(size, text.x + size * 0.6f);
            const bool key = kind == InputKind::keyboard;
            draw->AddRectFilled(ImVec2(x, at.y), ImVec2(x + w, at.y + size),
                                key ? IM_COL32(222, 232, 250, int(235 * alpha)) : IM_COL32(60, 70, 96, int(235 * alpha)), size * 0.3f);
            draw->AddText(font, font->FontSize, ImVec2(x + (w - text.x) * 0.5f, at.y + (size - text.y) * 0.5f),
                          key ? IM_COL32(20, 30, 60, int(255 * alpha)) : ink, name);
            x += w + size * 0.2f;
        }
        return x - at.x - size * 0.2f;
    }
    if (kind == InputKind::keyboard) {
        const char* key = prompt == Prompt::confirm ? "Enter" : prompt == Prompt::back ? "Esc" : "Enter";
        const ImVec2 text = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0, key);
        const float w = (std::max)(size, text.x + size * 0.6f);
        draw->AddRectFilled(ImVec2(at.x, at.y + 2), ImVec2(at.x + w, at.y + size + 2), IM_COL32(0, 0, 0, int(90 * alpha)), size * 0.22f);
        draw->AddRectFilled(at, ImVec2(at.x + w, at.y + size), IM_COL32(222, 232, 250, int(235 * alpha)), size * 0.22f);
        draw->AddText(font, font->FontSize, ImVec2(at.x + (w - text.x) * 0.5f, at.y + (size - text.y) * 0.5f),
                      IM_COL32(20, 30, 60, int(255 * alpha)), key);
        return w;
    }
    if (prompt == Prompt::start) {
        // A pill with the three lines of a menu button.
        const float w = size * 1.5f;
        draw->AddRectFilled(at, ImVec2(at.x + w, at.y + size), IM_COL32(60, 70, 96, int(235 * alpha)), r);
        for (int i = -1; i <= 1; ++i)
            draw->AddLine(ImVec2(at.x + w * 0.33f, c.y + i * size * 0.18f), ImVec2(at.x + w * 0.67f, c.y + i * size * 0.18f), ink, size * 0.09f);
        return w;
    }
    if (kind == InputKind::xbox) {
        const bool confirm = prompt == Prompt::confirm;
        draw->AddCircleFilled(c, r, confirm ? IM_COL32(64, 170, 70, int(245 * alpha)) : IM_COL32(210, 60, 55, int(245 * alpha)), 32);
        const char* letter = confirm ? "A" : "B";
        const ImVec2 text = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0, letter);
        draw->AddText(font, font->FontSize, ImVec2(c.x - text.x * 0.5f, c.y - text.y * 0.5f), ink, letter);
        return size;
    }
    // PlayStation: the cross confirms, the circle goes back.
    draw->AddCircleFilled(c, r, IM_COL32(40, 44, 58, int(245 * alpha)), 32);
    if (prompt == Prompt::confirm) {
        const float k = r * 0.42f;
        const ImU32 blue = IM_COL32(130, 170, 255, int(255 * alpha));
        draw->AddLine(ImVec2(c.x - k, c.y - k), ImVec2(c.x + k, c.y + k), blue, size * 0.1f);
        draw->AddLine(ImVec2(c.x - k, c.y + k), ImVec2(c.x + k, c.y - k), blue, size * 0.1f);
    } else {
        draw->AddCircle(c, r * 0.45f, IM_COL32(255, 105, 110, int(255 * alpha)), 24, size * 0.1f);
    }
    return size;
}

// ---------------------------------------------------------------- app
enum class Page { Settings, Stopped, Install, Installing, Installed };
enum Tab { GeneralTab, DisplayTab, SoundTab, ControlsTab, MotionTab, AvatarTab, ModsTab, AchievementsTab, FilesTab, TestTab, TabCount };
enum class Question { none, quit, cancel_install, quit_during_install, online_unreachable };

// An installation running on its own thread; the page reads its progress.
struct Installation {
    std::thread worker;
    std::atomic<bool> cancel{false}, finished{false};
    std::mutex lock;
    sfr::InstallStage stage = sfr::InstallStage::checking;
    uint64_t done = 0, total = 0;
    std::string item, error;
    bool cancelled = false;
    std::chrono::steady_clock::time_point copy_started{};
};

uint64_t free_bytes(const fs::path& directory) {
    std::error_code error;
    const auto space = fs::space(directory, error);
    return error ? 0 : space.available;
}

double gigabytes(uint64_t bytes) { return double(bytes) / (1024.0 * 1024.0 * 1024.0); }

// Layout, in unscaled pixels of the 1120 x 700 window.
constexpr float top_bar = 88, bottom_bar = 96, margin = 44;

struct Launcher {
    // Hides the launcher while the game runs, shows it again after.
    std::function<void(bool)> show_window = [](bool) {};
    fs::path directory, settings_file, log_file, runtime_root;
    sfr::LauncherSettings settings;
    bool avatar_model_import_failed = false;
    sfr::UiSounds ui_sounds;
    Fonts fonts;
    float scale = 1.0f;
    Page page = Page::Settings;
    int tab = GeneralTab;
    float tab_fade = 1.0f;
    // The host's cameras, listed while the camera setting is on.
    std::vector<std::string> cameras;
    std::string cameras_listed_for = "off";
    // Trying the chosen camera: a camera that opens does not always send
    // anything (a phone camera whose phone is elsewhere, a capture card with
    // nothing plugged in), and the game can only stand there looking puzzled.
    // The answer takes seconds, so it is found on a thread of its own.
    enum class CameraTrial { none, looking, pictures, silent, closed };
    std::atomic<CameraTrial> camera_trial{CameraTrial::none};
    std::jthread camera_trial_worker;
    // Why the preview could not open the Kinect, kept after its window
    // closes: which step is missing, the SDK, the sensor (unplugged, or its
    // power adapter not in), or starting it.
    std::string kinect_failure;
    // The camera choice under the pointer while its list is open, or -1.
    int v2_view_hovered = -1;
    bool advanced_open = false, voice_open = false;
    int camera_hovered = -1;
    // The preview window, when open, holds the Kinect (one session a
    // process); it has the tilt buttons.
    std::unique_ptr<sfr::KinectPreviewWindow> kinect_preview;
    // The webcam's own pictures, in a window (Windows): what Test cannot say.
    std::unique_ptr<sfr::CameraPreviewWindow> camera_preview;
    // The launcher slides in (appear rises to 1) and out before the game
    // starts (leaving, appear falls to 0).
    float appear = 0.0f, page_fade = 0.0f;
    bool leaving = false;
    bool quit_now = false;  // the window closes after this frame
    bool focus_start = true;
    const char* status = nullptr;
    bool status_error = false;
    uint32_t exit_code = 0;
    std::vector<std::string> stopped_lines;
    std::unique_ptr<sfr::launcher::GameProcess> game;
    uint32_t desktop_width = 1920, desktop_height = 1080;
    // The resolutions the system reports for the primary display (Windows: its
    // display modes); the common sizes and the desktop's are added to them.
    std::vector<sfr::WindowSize> reported_sizes;
    // The Window size list's "Custom" entry: chosen this session, and the last
    // size typed (0 until one is).
    bool window_size_custom = false;
    uint32_t custom_width = 0, custom_height = 0;
    InputKind input = InputKind::keyboard;
    ImGuiID last_nav = 0;
    Question question = Question::none;
    float question_fade = 0.0f;
    bool question_focus = false;
    // Reaching the online server (live_connect.h): Test connection, and the
    // same check when Start is pressed while joining a host. The check takes
    // up to 3 s, on a thread of its own that may outlive the launcher's wait.
    struct OnlineCheck {
        std::atomic<bool> done{false};
        sfr::LiveCheck result;  // written before done
    };
    std::shared_ptr<OnlineCheck> online_check;  // the one running, if any
    // The update notice (update_check.h, Issue #365): this build's version
    // (SFR_TEST_UPDATE_CURRENT_VERSION stands in for it in tests), and the
    // hourly check, running on its own thread.
    struct UpdateCheck {
        std::atomic<bool> done{false};
        sfr::update::CheckResult result;  // written before done
    };
    std::string current_version = [] {
        const char* test = std::getenv("SFR_TEST_UPDATE_CURRENT_VERSION");
        return std::string(test && *test ? test : sfr::update::build_version());
    }();
    std::shared_ptr<UpdateCheck> update_check;
    bool update_check_started = false;
    std::chrono::steady_clock::time_point update_due_looked = std::chrono::steady_clock::now();
    std::string online_checked;                 // the address it is for
    bool online_check_starts = false;           // Start waits for it
    std::string online_result;                  // what the last one found, shown under the address
    bool online_result_good = false;
    bool online_result_shown = true;            // scrolled into view once it arrives
    std::string question_detail;                // the online question's text
    // This device's addresses, listed when hosting is turned on.
    std::vector<std::string> own_addresses;
    bool own_addresses_listed = false;
    // The install pages.
    fs::path source;
    sfr::SourceSummary summary;
    double disc_search_at = -1.0e9;  // when the Install page last looked for a disc image (iOS)
    uint64_t available = 0;
    std::unique_ptr<Installation> installation;
    std::string install_error;
    bool install_cancelled = false;
    float shown_progress = 0.0f;
    double installed_at = 0.0;

    fs::path game_directory() const { return directory / "game"; }

    // The checkout's shader tools, or a shaders.pack beside the launcher.
    bool shaders_available() const {
        std::error_code error;
        return !runtime_root.empty() || !sfr::shader_tool_environment(directory).empty() ||
               fs::is_regular_file(directory / "shaders.pack", error);
    }

    bool files_ready() const {
        return sfr::is_image_directory(settings.image_directory) && sfr::is_asset_directory(settings.asset_directory);
    }

    void set_page(Page next) {
        page = next;
        page_fade = 0.0f;
        focus_start = true;
    }

    // ------------------------------------------------ updates
    // At most once an hour (the answer is kept in settings.ini), never in the
    // way: the check runs on its own thread, times out in seconds and fails
    // silently, and Start does not wait for it.
    void start_update_check() {
        update_check_started = true;
        if (!settings.check_updates || current_version.empty()) {
            std::fprintf(stderr, "LAUNCHER_UPDATE_CHECK skipped=%s current=%s\n", settings.check_updates ? "no_version" : "off",
                         current_version.c_str());
            return;
        }
        const int64_t now = int64_t(std::time(nullptr));
        if (!sfr::update::check_due(settings.update_checked_at, now)) {
            std::fprintf(stderr, "LAUNCHER_UPDATE_CHECK skipped=checked_recently current=%s latest=%s newer=%d\n", current_version.c_str(),
                         settings.update_version.c_str(), int(update_available()));
            return;
        }
        auto check = std::make_shared<UpdateCheck>();
        update_check = check;
        std::thread([check, version = current_version] {
            check->result = sfr::update::run_check(sfr::launcher::fetch_https, version, sfr::update::this_platform());
            check->done.store(true, std::memory_order_release);
        }).detach();
    }

    void poll_update_check() {
        if (!update_check_started) start_update_check();
        // A launcher left open (or, on Android, come back from the game) asks
        // again once the hour is over. Looked at once a minute, so at most a
        // minute late.
        const auto now = std::chrono::steady_clock::now();
        if (!update_check && now - update_due_looked >= std::chrono::minutes(1)) {
            update_due_looked = now;
            if (settings.check_updates && !current_version.empty() &&
                sfr::update::check_due(settings.update_checked_at, int64_t(std::time(nullptr))))
                start_update_check();
        }
        if (!update_check || !update_check->done.load(std::memory_order_acquire)) return;
        const sfr::update::CheckResult result = update_check->result;
        update_check.reset();
        // Asked now, whatever the answer: a failed check also waits for the
        // next hour, so a launcher without a network never asks at every start.
        settings.update_checked_at = int64_t(std::time(nullptr));
        if (result.found) {
            settings.update_version = result.found->version;
            settings.update_url = result.found->url;
        }
        std::fprintf(stderr, "LAUNCHER_UPDATE_CHECK outcome=%s current=%s latest=%s newer=%d url=%s\n",
                     sfr::update::outcome_name(result.outcome), current_version.c_str(), settings.update_version.c_str(),
                     int(update_available()), settings.update_url.c_str());
        sfr::save_launcher_settings(settings_file, settings);
    }

    // A newer release than this one is known (and the player wants to hear).
    bool update_available() const {
        return settings.check_updates && !settings.update_url.empty() &&
               sfr::update::is_newer(settings.update_version, current_version);
    }

    void open_update() {
        std::fprintf(stderr, "LAUNCHER_UPDATE_OPEN url=%s\n", settings.update_url.c_str());
        sfr::launcher::open_url(settings.update_url.c_str());
    }

    std::string update_notice_text() const {
        char text[160];
        std::snprintf(text, sizeof text, tr(UpdateAvailable), settings.update_version.c_str());
        return text;
    }

    // The top bar's notice, left of the language button: "Version X is
    // available" with a download arrow, opening the file in the browser. The
    // mouse's and touch's way, as the language button; keys and pads have
    // the same button in General > Updates.
    float update_button_width() const {
        if (!update_available()) return 0.0f;
        const std::string text = update_notice_text();
        return fonts.tiny->CalcTextSizeA(fonts.tiny->FontSize, FLT_MAX, 0, text.c_str()).x + 56 * scale;
    }

    void update_button(ImVec2 size) {
        const float width = update_button_width();
        if (width <= 0) return;
        const float shown = ease_out(appear);
        const float height = 36 * scale;
        const ImVec2 at(size.x - margin * scale - language_button_width() - 12 * scale - width + (1.0f - shown) * 60 * scale,
                        top_bar * scale * shown - top_bar * scale + 24 * scale);
        ImGui::SetCursorScreenPos(at);
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        const bool pressed = ImGui::InvisibleButton("##update-button", ImVec2(width, height));
        ImGui::PopItemFlag();
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 end(at.x + width, at.y + height);
        draw->AddRectFilled(at, end, hovered ? IM_COL32(40, 110, 90, 235) : IM_COL32(18, 70, 60, 210), height * 0.5f);
        draw->AddRect(at, end, IM_COL32(110, 240, 170, hovered ? 240 : 150), height * 0.5f, 0, 1.5f * scale);
        // A download arrow: a shaft, its head and the tray under it.
        const ImU32 ink = IM_COL32(220, 255, 235, 245);
        const float cx = at.x + height * 0.5f + 2 * scale, cy = at.y + height * 0.5f, r = height * 0.26f;
        draw->AddLine(ImVec2(cx, cy - r), ImVec2(cx, cy + r * 0.45f), ink, 1.8f * scale);
        draw->AddTriangleFilled(ImVec2(cx - r * 0.6f, cy), ImVec2(cx + r * 0.6f, cy), ImVec2(cx, cy + r * 0.7f), ink);
        draw->AddLine(ImVec2(cx - r, cy + r), ImVec2(cx + r, cy + r), ink, 1.8f * scale);
        const std::string text = update_notice_text();
        const ImVec2 text_size = fonts.tiny->CalcTextSizeA(fonts.tiny->FontSize, FLT_MAX, 0, text.c_str());
        draw->AddText(fonts.tiny, fonts.tiny->FontSize, ImVec2(cx + r + 12 * scale, at.y + (height - text_size.y) * 0.5f), ink, text.c_str());
        if (pressed) {
            ::play(sfr::UiSound::confirm);
            open_update();
        }
    }

    // General > Updates.
    void update_settings() {
        settings_section(SectionUpdates);
        const float switch_width = ImGui::GetFrameHeight() * 1.9f;
        setting_row(tr(CheckUpdatesLabel), tr(CheckUpdatesHint), switch_width, scale, [&] {
            if (toggle("##check_updates", &settings.check_updates)) {
                if (settings.check_updates && !update_check) start_update_check();
                sfr::save_launcher_settings(settings_file, settings);
            }
        });
        if (update_available()) {
            const std::string text = update_notice_text();
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.55f, 1), "%s", text.c_str());
            ImGui::SameLine();
            if (small_button(tr(UpdateDownload), scale)) open_update();
        } else if (settings.check_updates && !settings.update_version.empty() && !current_version.empty() &&
                   !sfr::update::is_newer(settings.update_version, current_version)) {
            char text[160];
            std::snprintf(text, sizeof text, tr(UpdateNone), current_version.c_str());
            ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
            ImGui::TextUnformatted(text);
            ImGui::PopStyleColor();
        }
        ImGui::Dummy(ImVec2(0, 4 * scale));
    }

    // ------------------------------------------------ online
    void start_online_check(bool then_start) {
        auto check = std::make_shared<OnlineCheck>();
        online_check = check;
        online_checked = settings.online_server;
        online_check_starts = then_start;
        online_result.clear();
        std::thread([check, server = settings.online_server, password = settings.online_password] {
            check->result = sfr::check_live_server(server, 3000, password);
            check->done.store(true, std::memory_order_release);
        }).detach();
    }

    bool online_checking() const { return online_check && !online_check->done.load(std::memory_order_acquire); }

    // What a check found, in the player's words: what is wrong and what to do.
    std::string describe(const sfr::LiveCheck& check) const {
        const auto server = sfr::parse_live_server(online_checked);
        const std::string host = !check.address.empty() ? check.address : server ? server->host : online_checked;
        const unsigned port = server ? server->port : sfr::live_default_port;
        const Text text = check.reach == sfr::LiveReach::ok ? OnlineReachOk
                        : check.reach == sfr::LiveReach::older ? OnlineReachOlder
                        : check.reach == sfr::LiveReach::newer ? OnlineReachNewer
                        : check.reach == sfr::LiveReach::bad_address ? OnlineReachBadAddress
                        : check.reach == sfr::LiveReach::not_found ? OnlineReachNotFound
                        : check.reach == sfr::LiveReach::refused ? OnlineReachRefused
                        : check.reach == sfr::LiveReach::no_answer ? OnlineReachNoAnswer
                        : check.reach == sfr::LiveReach::password_required ? OnlineReachPasswordRequired
                        : check.reach == sfr::LiveReach::wrong_password ? OnlineReachWrongPassword : OnlineReachUnexpected;
        char line[640];
        std::snprintf(line, sizeof line, tr(text), host.c_str(), port);
        return line;
    }

    // Each frame: a check that has finished shows its result, and Start
    // goes on (the game can join) or asks.
    void poll_online_check() {
        if (!online_check || !online_check->done.load(std::memory_order_acquire)) return;
        const sfr::LiveCheck result = online_check->result;
        online_check.reset();
        // An address changed since the check was asked for is not this one's.
        if (online_checked != settings.online_server && !online_check_starts) return;
        // An older release's server lacks only the check itself: joining it works.
        const bool joins = result.reach == sfr::LiveReach::ok || result.reach == sfr::LiveReach::older;
        online_result = describe(result);
        online_result_good = result.reach == sfr::LiveReach::ok;
        online_result_shown = false;
        std::fprintf(stderr, "LAUNCHER_ONLINE_CHECK server=%s reach=%s address=%s version=%d text=%s\n", online_checked.c_str(),
                     sfr::live_reach_name(result.reach), result.address.c_str(), result.version, online_result.c_str());
        if (!online_check_starts) {
            ::play(joins ? sfr::UiSound::confirm : sfr::UiSound::error);
            return;
        }
        online_check_starts = false;
        status = nullptr;
        if (joins) {
            leaving = true;
            return;
        }
        question_detail = online_result;
        ::play(sfr::UiSound::error);
        ask(Question::online_unreachable);
    }

    // ------------------------------------------------ game
    void play() {
        sfr::save_launcher_settings(settings_file, settings);
        std::error_code error;
        const fs::path program = sfr::launcher::game_program(directory);
        if (!program.empty() && !fs::is_regular_file(program, error)) {
            status = tr(MissingGame); status_error = true;
            ::play(sfr::UiSound::error);
            return;
        }
        if (!files_ready()) {
            status = tr(MissingFiles); status_error = true;
            tab = FilesTab; tab_fade = 0.0f;
            ::play(sfr::UiSound::error);
            return;
        }
        // Joining a host: first the same check as Test connection, so a
        // server that is not there is said now, not by a missing menu.
        if (settings.online && !settings.online_host) {
            if (online_check_starts) return;  // already checking
            status = tr(OnlineChecking); status_error = false;
            start_online_check(true);
            return;
        }
        leaving = true;  // the game starts once the launcher has slid away
    }

    void launch_now() {
        leaving = false;
        // The game opens the Kinect and the camera itself.
        kinect_preview.reset();
        camera_preview.reset();  // returns once the camera is closed
        sfr::save_launcher_settings(settings_file, settings);
        game = sfr::launcher::start_game(settings, directory, log_file);
        if (!game) {
            status = tr(LaunchFailed); status_error = true;
            ::play(sfr::UiSound::error);
            return;
        }
        show_window(false);
    }

    // The game ended: a closed window ends the launcher too; anything else
    // brings it back with the reason.
    bool game_ended() {
        exit_code = game->exit_code().value_or(0);
        game.reset();
        stopped_lines = log_tail(log_file, 14);
        achievements.stale = true;  // the game may have awarded some
        bool closed = exit_code == 0;
        for (const auto& line : stopped_lines)
            if (line.find("STOP window-closed") != std::string::npos) closed = true;
        appear = 0.0f;
        if (closed) {
            if (sfr::launcher::quit_with_game()) return false;
            set_page(Page::Settings);
        } else {
            set_page(Page::Stopped);
            ::play(sfr::UiSound::error);
        }
        show_window(true);
        return true;
    }

    // ------------------------------------------------ back and questions
    void ask(Question which) {
        question = which;
        question_fade = 0.0f;
        question_focus = true;
        ::play(sfr::UiSound::move);
    }

    // B or Escape.
    void back() {
        switch (page) {
        case Page::Settings: ask(Question::quit); break;
        case Page::Install:
            if (files_ready()) { set_page(Page::Settings); ::play(sfr::UiSound::back); }
            else ask(Question::quit);
            break;
        case Page::Installing:
            if (!installation->cancel) ask(Question::cancel_install);
            break;
        case Page::Stopped:
        case Page::Installed:
            status = nullptr;
            set_page(Page::Settings);
            ::play(sfr::UiSound::back);
            break;
        }
    }

    // The window's close button: at once, unless it would cut an install short.
    void close_requested() {
        if (installation) ask(Question::quit_during_install);
        else quit_now = true;
    }

    void answer(bool yes) {
        const Question asked = question;
        question = Question::none;
        ::play(yes ? sfr::UiSound::confirm : sfr::UiSound::back);
        focus_start = true;
        if (!yes) return;
        if (asked == Question::quit) quit_now = true;
        else if (asked == Question::online_unreachable) leaving = true;  // the game keeps trying
        else if (asked == Question::cancel_install && installation) installation->cancel = true;
        else if (asked == Question::quit_during_install) quit_now = true;  // abandon_install cleans up
    }

    void question_box(ImVec2 size) {
        if (question == Question::none) return;
        if (!ImGui::IsPopupOpen("##question")) ImGui::OpenPopup("##question");
        question_fade = approach(question_fade, 1.0f, 12.0f);
        const bool online = question == Question::online_unreachable;
        const Text title = question == Question::quit ? QuitTitle : online ? OnlineFailedTitle : CancelInstallTitle;
        const std::string text = online ? question_detail + "\n\n" + tr(OnlineFailedRetry)
                                        : tr(question == Question::quit ? QuitText : CancelInstallText);
        const float width = 520 * scale;
        ImGui::SetNextWindowPos(ImVec2(size.x * 0.5f, size.y * 0.5f + (1.0f - ease_out(question_fade)) * 30 * scale),
                                ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(width, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, question_fade);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(32 * scale, 26 * scale));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 16 * scale);  // a modal takes the window style
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(cyan.x, cyan.y, cyan.z, 0.45f));
        if (ImGui::BeginPopupModal("##question", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const ImVec2 at = ImGui::GetWindowPos();
            draw->AddRectFilled(ImVec2(at.x + 20 * scale, at.y), ImVec2(at.x + width - 20 * scale, at.y + 3 * scale), color(cyan, 1.0f));
            ImGui::PushFont(fonts.heading);
            ImGui::TextUnformatted(tr(title));
            ImGui::PopFont();
            ImGui::PushTextWrapPos(width - 32 * scale);
            ImGui::TextColored(dim_text, "%s", wrapped(text.c_str(), room_to(width - 32 * scale)).c_str());
            ImGui::PopTextWrapPos();
            ImGui::Dummy(ImVec2(0, 14 * scale));
            const char* yes_label = tr(online ? OnlineStartAnyway : Yes);
            const char* no_label = tr(online ? Cancel : No);
            ImGui::PushFont(fonts.heading);
            const float button_width = (std::max)({140 * scale, ImGui::CalcTextSize(yes_label).x + 40 * scale,
                                                   ImGui::CalcTextSize(no_label).x + 40 * scale});
            const float button_height = 44 * scale;
            ImGui::SetCursorPosX(width - 32 * scale - button_width * 2 - 12 * scale);
            bool yes = false, no = false;
            if (big_button(yes_label, ImVec2(button_width, button_height), false, scale)) yes = true;
            ImGui::SameLine(0, 12 * scale);
            if (question_focus && ImGui::GetFrameCount() > 2) {
                // "No" first: a stray press never quits or cancels.
                focus_next();
                question_focus = false;
            }
            if (big_button(no_label, ImVec2(button_width, button_height), true, scale)) no = true;
            ImGui::PopFont();
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) no = true;
            if (yes || no) {
                ImGui::CloseCurrentPopup();
                answer(yes);
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(4);
    }

    // ------------------------------------------------ chrome
    // The bars at the top and bottom, sliding in with appear.
    // ------------------------------------------------ language
    void set_language(const char* code) {
        if (settings.language == code) return;
        settings.language = code;
        apply_language(settings.language);
        sfr::save_launcher_settings(settings_file, settings);
        ::play(sfr::UiSound::confirm);
    }

    // The choice in General (reachable with keys and pads).
    void language_row() {
        const float combo_width = 300 * scale;
        setting_row(tr(LanguageLabel), tr(LanguageHint), combo_width, scale, [&] {
            ImGui::SetNextItemWidth(combo_width);
            const auto current = std::find_if(languages.begin(), languages.end(),
                                              [&](const auto& item) { return settings.language == item.first; });
            if (ImGui::BeginCombo("##language", tr(current != languages.end() ? current->second : LanguageSystem))) {
                for (const auto& [code, name] : languages) {
                    const bool chosen = settings.language == code;
                    const bool usable = chinese_available || std::string_view(code) != "zh-TW";
                    if (ImGui::Selectable(language_name(code, name), chosen, usable ? 0 : ImGuiSelectableFlags_Disabled)) set_language(code);
                    if (chosen) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        });
    }

    float language_button_width() const { return 104 * scale; }

    // The top bar's right corner: a globe and the language, a menu of the
    // three choices (the mouse's and touch's way; keys use the Display tab).
    void language_button(ImVec2 size) {
        const float shown = ease_out(appear);
        const float width = language_button_width(), height = 36 * scale;
        const ImVec2 at(size.x - margin * scale - width + (1.0f - shown) * 60 * scale,
                        top_bar * scale * shown - top_bar * scale + 24 * scale);
        ImGui::SetCursorScreenPos(at);
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        const bool pressed = ImGui::InvisibleButton("##language-button", ImVec2(width, height));
        ImGui::PopItemFlag();
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 end(at.x + width, at.y + height);
        draw->AddRectFilled(at, end, hovered ? IM_COL32(40, 70, 130, 230) : IM_COL32(20, 34, 70, 200), height * 0.5f);
        draw->AddRect(at, end, color(cyan, hovered ? 0.9f : 0.45f), height * 0.5f, 0, 1.5f * scale);
        // The globe: a circle, its equator and a meridian.
        const float r = height * 0.28f;
        const ImVec2 globe(at.x + height * 0.5f + 2 * scale, at.y + height * 0.5f);
        const ImU32 ink = IM_COL32(220, 235, 255, 240);
        draw->AddCircle(globe, r, ink, 24, 1.6f * scale);
        draw->AddLine(ImVec2(globe.x - r, globe.y), ImVec2(globe.x + r, globe.y), ink, 1.2f * scale);
        draw->AddEllipse(globe, ImVec2(r * 0.45f, r), ink, 0.0f, 20, 1.2f * scale);
        const char* short_name = language == 1 ? "中文" : "EN";
        const ImVec2 text = fonts.tiny->CalcTextSizeA(fonts.tiny->FontSize, FLT_MAX, 0, short_name);
        draw->AddText(fonts.tiny, fonts.tiny->FontSize,
                      ImVec2(globe.x + r + 10 * scale + (end.x - globe.x - r - 10 * scale - text.x) * 0.5f - 6 * scale,
                             at.y + (height - text.y) * 0.5f), ink, short_name);
        if (pressed) {
            ImGui::OpenPopup("##languages");
            ::play(sfr::UiSound::move);
        }
        ImGui::SetNextWindowPos(ImVec2(end.x, end.y + 6 * scale), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * scale, 10 * scale));
        if (ImGui::BeginPopup("##languages")) {
            for (const auto& [code, name] : languages) {
                const bool chosen = settings.language == code;
                const bool usable = chinese_available || std::string_view(code) != "zh-TW";
                if (ImGui::Selectable(language_name(code, name), chosen, usable ? 0 : ImGuiSelectableFlags_Disabled, ImVec2(200 * scale, ImGui::GetFrameHeight())))
                    set_language(code);
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();
    }

    void bars(ImVec2 size, const char* label, bool breathing, float right_reserved = 0.0f) {
        ImDrawList* draw = ImGui::GetBackgroundDrawList();
        const float t = float(ImGui::GetTime());
        const float shown = ease_out(appear);
        const float top = top_bar * scale * shown, bottom = size.y - bottom_bar * scale * shown;
        const float left = -screen_bleed.x, right = size.x + screen_bleed.z;
        // Top bar.
        draw->AddRectFilledMultiColor(ImVec2(left, -screen_bleed.y), ImVec2(right, top), IM_COL32(3, 8, 24, 235), IM_COL32(8, 6, 30, 235),
                                      IM_COL32(6, 16, 44, 225), IM_COL32(6, 16, 44, 225));
        for (float y = 2; y < top; y += 3 * scale) draw->AddLine(ImVec2(left, y), ImVec2(right, y), IM_COL32(120, 180, 255, 7));
        const auto edge = [&](float y, bool down) {
            draw->AddRectFilledMultiColor(ImVec2(left, y - 1 * scale), ImVec2(right, y + 1 * scale), color(cyan, 0.9f * shown),
                                          color(accent, 0.15f * shown), color(accent, 0.15f * shown), color(cyan, 0.9f * shown));
            const float glow = 14 * scale * (down ? 1.0f : -1.0f);
            draw->AddRectFilledMultiColor(ImVec2(left, y), ImVec2(size.x * 0.6f, y + glow), color(cyan, 0.18f * shown),
                                          color(cyan, 0.0f), color(cyan, 0.0f), color(cyan, 0.0f));
        };
        edge(top, true);
        // Chevrons streaming right across the top bar's right side.
        for (int i = 0; i < 9; ++i) {
            const float phase = std::fmod(t * 0.9f + i / 9.0f, 1.0f);
            const float x = size.x - 330 * scale + phase * 300 * scale, y = top - 44 * scale;
            const float a = std::sin(phase * 3.14159f) * 0.35f * shown;
            const float h = 10 * scale;
            draw->AddTriangleFilled(ImVec2(x, y - h), ImVec2(x + 9 * scale, y), ImVec2(x, y + h), color(cyan, a));
            draw->AddTriangleFilled(ImVec2(x - 6 * scale, y - h), ImVec2(x + 3 * scale, y), ImVec2(x - 6 * scale, y + h), IM_COL32(6, 16, 44, 255));
        }
        // The logo: FREE RIDERS in black italic, RECOMPILED beside it.
        const float title_x = margin * scale - (1.0f - shown) * 60 * scale;
        const float title_y = top - top_bar * scale + 18 * scale;
        const char* logo = "FREE RIDERS";
        draw->AddText(fonts.title, fonts.title->FontSize, ImVec2(title_x + 3 * scale, title_y + 3 * scale), IM_COL32(0, 0, 0, int(120 * shown)), logo);
        draw->AddText(fonts.title, fonts.title->FontSize, ImVec2(title_x, title_y), color(ImVec4(1, 1, 1, 1), shown), logo);
        const ImVec2 logo_size = fonts.title->CalcTextSizeA(fonts.title->FontSize, FLT_MAX, 0, logo);
        draw->AddText(fonts.tiny, fonts.tiny->FontSize, ImVec2(title_x + logo_size.x + 12 * scale, title_y + logo_size.y - fonts.tiny->FontSize - 8 * scale),
                      color(cyan, shown), "RECOMPILED");
        // The page's name on the right, breathing while installing.
        const float breath = breathing ? 0.55f + 0.45f * (0.5f + 0.5f * std::sin(t * 3.0f)) : 1.0f;
        const ImVec2 label_size = fonts.heading->CalcTextSizeA(fonts.heading->FontSize, FLT_MAX, 0, label);
        const float label_x = size.x - margin * scale - right_reserved - (right_reserved > 0 ? 18 * scale : 0.0f) - label_size.x +
                              (1.0f - shown) * 60 * scale;
        // Left out where the buttons on the right (the update notice) would
        // push it into the logo.
        const float logo_end = title_x + logo_size.x + 12 * scale +
                               fonts.tiny->CalcTextSizeA(fonts.tiny->FontSize, FLT_MAX, 0, "RECOMPILED").x + 18 * scale;
        if (label_x >= logo_end)
            draw->AddText(fonts.heading, fonts.heading->FontSize, ImVec2(label_x, title_y + 8 * scale),
                          color(accent_bright, shown * breath), label);
        // Bottom bar.
        draw->AddRectFilledMultiColor(ImVec2(left, bottom), ImVec2(right, size.y + screen_bleed.w), IM_COL32(6, 16, 44, 225),
                                      IM_COL32(6, 16, 44, 225), IM_COL32(3, 8, 24, 240), IM_COL32(8, 6, 30, 240));
        for (float y = bottom + 2; y < size.y + screen_bleed.w; y += 3 * scale)
            draw->AddLine(ImVec2(left, y), ImVec2(right, y), IM_COL32(120, 180, 255, 7));
        edge(bottom, false);
    }

    // What the buttons do on this page, drawn at the bottom left.
    void guide(ImVec2 size, std::initializer_list<std::pair<Prompt, Text>> entries) {
#if defined(__ANDROID__) || defined(SFR_IOS)
        if (input == InputKind::keyboard) return;  // touch: the buttons speak for themselves
#endif
        ImDrawList* draw = ImGui::GetBackgroundDrawList();
        const float shown = ease_out(appear);
        const float icon = 26 * scale;
        float x = margin * scale;
        const float y = size.y - bottom_bar * scale * shown + (bottom_bar * scale - icon) * 0.5f;
        for (const auto& [prompt, text] : entries) {
            if (prompt == Prompt::start && input == InputKind::keyboard) continue;
            x += draw_prompt(draw, ImVec2(x, y), icon, input, prompt, fonts.tiny, shown) + 8 * scale;
            const ImVec2 text_size = fonts.body->CalcTextSizeA(fonts.body->FontSize, FLT_MAX, 0, tr(text));
            draw->AddText(fonts.body, fonts.body->FontSize, ImVec2(x, y + (icon - text_size.y) * 0.5f), color(ImVec4(1, 1, 1, 0.9f), shown), tr(text));
            x += text_size.x + 26 * scale;
        }
    }

    // Right-aligned action buttons in the bottom bar; returns the pressed one.
    int actions(ImVec2 size, std::initializer_list<std::pair<const char*, bool>> buttons, int focus, bool disabled_last = false) {
        const float height = 50 * scale, gap = 14 * scale;
        std::vector<float> widths;
        float total = 0;
        ImGui::PushFont(fonts.heading);
        for (const auto& [label, primary] : buttons) {
            widths.push_back((std::max)(primary ? 210 * scale : 150 * scale, ImGui::CalcTextSize(label).x + 50 * scale));
            total += widths.back();
        }
        total += gap * float(buttons.size() - 1);
        const float shown = ease_out(appear);
        float x = size.x - margin * scale - total;
        const float y = size.y - bottom_bar * scale * shown + (bottom_bar * scale - height) * 0.5f;
        int pressed = -1, index = 0;
        for (const auto& [label, primary] : buttons) {
            ImGui::SetCursorPos(ImVec2(x, y));
            const bool last = index == int(buttons.size()) - 1;
            if (last && disabled_last) ImGui::BeginDisabled();
            if (index == focus && focus_start && ImGui::GetFrameCount() > 2 && !(last && disabled_last)) {
                focus_next();
                focus_start = false;
            }
            if (big_button(label, ImVec2(widths[index], height), primary, scale)) pressed = index;
            if (last && disabled_last) ImGui::EndDisabled();
            x += widths[index] + gap;
            ++index;
        }
        ImGui::PopFont();
        return pressed;
    }

    // The page's content area, sliding in from the right as it appears.
    float content_top() const { return (top_bar + 26) * scale; }
    float content_bottom(ImVec2 size) const { return size.y - (bottom_bar + 18) * scale; }
    float slide() const { return (1.0f - ease_out(page_fade)) * 36 * scale; }

    void page_heading(const char* title, ImVec4 tint = ImVec4(1, 1, 1, 1)) {
        ImGui::SetCursorPos(ImVec2(margin * scale + slide(), content_top()));
        ImGui::PushFont(fonts.heading);
        ImGui::TextColored(tint, "%s", title);
        ImGui::PopFont();
        const ImVec2 min = ImGui::GetItemRectMin();
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(min.x, ImGui::GetItemRectMax().y + 4 * scale),
                                                  ImVec2(min.x + 48 * scale * ease_out(page_fade), ImGui::GetItemRectMax().y + 7 * scale),
                                                  color(cyan, 1.0f), 2 * scale);
        ImGui::Dummy(ImVec2(0, 8 * scale));
    }

    // ------------------------------------------------ settings
    // The categories: clicked with the mouse, or stepped through with LB/RB
    // (L1/R1, Q/E, Page Up/Down); Up and Down stay among the options.
    void tab_list(ImVec2 size) {
        const float left = ImGui::GetCursorPosX();
        ImGui::PushFont(fonts.heading);
        constexpr Text names[TabCount] = {TabGeneral, TabDisplay, TabSound, TabControls, TabMotion, TabAvatar, TabMods, TabAchievements, TabFiles, TabTest};
        for (int i = 0; i < TabCount; ++i) {
            ImGui::SetCursorPosX(left);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            // Closer together when they would not all fit above the bottom.
            const float spacing = ImGui::GetStyle().ItemSpacing.y;
            const float height = (std::min)(ImGui::GetTextLineHeight() + 22 * scale, (size.y + spacing) / float(int(TabCount)) - spacing);
            ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
            ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(1, 1, 1, 0.06f));
            ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(1, 1, 1, 0.10f));
            ImGui::PushStyleColor(ImGuiCol_Text, i == tab ? ImVec4(1, 1, 1, 1) : dim_text);
            char id[64];
            std::snprintf(id, sizeof id, "      %s##tab%d", tr(names[i]), i);
            ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
            const bool clicked = ImGui::Selectable(id, i == tab, 0, ImVec2(size.x, height));
            ImGui::PopItemFlag();
            if (clicked) {
                select_tab(i);
            }
            ImGui::PopStyleColor(4);
            ImGui::PopStyleVar();
            if (i == tab) {
                float& marker = *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID("marker"), at.y);
                marker = approach(marker, at.y, 18.0f);
                ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x + 4 * scale, marker + 10 * scale),
                                                          ImVec2(at.x + 9 * scale, marker + height - 10 * scale),
                                                          color(cyan, 1.0f), 3 * scale);
            }
        }
        ImGui::PopFont();
    }

    void select_tab(int next) {
        if (tab == next) return;
        tab = next;
        tab_fade = 0.0f;
        focus_first_control = true;
        capturing = -1;
        ::play(sfr::UiSound::move);
    }

    void settings_section(Text label) {
        ImGui::Dummy(ImVec2(0, 4 * scale));
        ImGui::PushStyleColor(ImGuiCol_Text, cyan);
        ImGui::SeparatorText(tr(label));
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 4 * scale));
    }

    // A section heading that folds: the look of settings_section, with a
    // triangle instead of the dash (right when folded, down when open).
    void collapsible_section(Text label, bool& open) {
        ImGui::Dummy(ImVec2(0, 4 * scale));
        const char* text = tr(label);
        const float line_height = ImGui::GetTextLineHeight(), height = line_height + 6 * scale;
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        ImGui::PushID(text);
        if (ImGui::InvisibleButton("##section", ImVec2(width, height))) open = !open;
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemFocused();
        ImGui::PopID();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImU32 colour = color(cyan, hot ? 1.0f : 0.85f);
        const float half = line_height * 0.28f;
        const ImVec2 centre(start.x + half + 2 * scale, start.y + height * 0.5f);
        if (open)
            draw->AddTriangleFilled(ImVec2(centre.x - half, centre.y - half * 0.6f), ImVec2(centre.x + half, centre.y - half * 0.6f),
                                    ImVec2(centre.x, centre.y + half * 0.8f), colour);
        else
            draw->AddTriangleFilled(ImVec2(centre.x - half * 0.6f, centre.y - half), ImVec2(centre.x - half * 0.6f, centre.y + half),
                                    ImVec2(centre.x + half * 0.8f, centre.y), colour);
        const float text_x = start.x + 2 * half + 10 * scale;
        draw->AddText(ImVec2(text_x, start.y + 3 * scale), colour, text);
        const float line_x = text_x + ImGui::CalcTextSize(text).x + 8 * scale;
        draw->AddLine(ImVec2(line_x, centre.y), ImVec2(start.x + width, centre.y), ImGui::GetColorU32(ImGuiCol_Separator), 1.0f);
        ImGui::Dummy(ImVec2(0, 4 * scale));
    }

    void display_settings() {
        std::vector<sfr::WindowSize> sizes = reported_sizes;
        const bool original = settings.aspect_ratio == "16:9";
        const auto has = [&](uint32_t w, uint32_t h) {
            return std::any_of(sizes.begin(), sizes.end(), [&](const auto& s) { return s.width == w && s.height == h; });
        };
        const auto add = [&](uint32_t w, uint32_t h) {
            if (w < 160 || h < 160) return;
            if (!has(w, h)) sizes.push_back({w, h});
        };
        // The system's sizes, the common ones and the desktop's; any other
        // size is the Custom entry below, not added to the list.
        for (const auto& s : sfr::common_window_sizes()) add(s.width, s.height);
        add(desktop_width, desktop_height);
        std::sort(sizes.begin(), sizes.end(), [](const auto& a, const auto& b) {
            return uint64_t(a.width) * a.height < uint64_t(b.width) * b.height;
        });
        const auto name = [&](const sfr::WindowSize& s) {
            char text[128];
            if (s.width == desktop_width && s.height == desktop_height)
                std::snprintf(text, sizeof text, "%u x %u  (%s)", s.width, s.height, tr(DesktopSize));
            else std::snprintf(text, sizeof text, "%u x %u", s.width, s.height);
            return std::string(text);
        };
        // A size the list does not offer (typed here, or saved by an earlier
        // run) is the Custom entry. The list also holds the system's sizes,
        // so it is asked directly (sfr::is_listed_window_size knows only the
        // common and desktop sizes).
        const bool custom = window_size_custom || !has(settings.window_width, settings.window_height);
        const float combo_width = 300 * scale;
        const float switch_width = ImGui::GetFrameHeight() * 1.9f;
#ifndef __ANDROID__
        // The saved key stays "fullscreen": on is Borderless, off is Windowed.
        setting_row(tr(DisplayMode), tr(DisplayModeHint), combo_width, scale, [&] {
            ImGui::SetNextItemWidth(combo_width);
            if (ImGui::BeginCombo("##display_mode", tr(settings.fullscreen ? DisplayBorderless : DisplayWindowed))) {
                for (const bool borderless : {true, false}) {
                    const bool chosen = settings.fullscreen == borderless;
                    if (ImGui::Selectable(tr(borderless ? DisplayBorderless : DisplayWindowed), chosen)) {
                        settings.fullscreen = borderless;
                        ::play(sfr::UiSound::confirm);
                    }
                    if (chosen) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        });
#endif
        const auto aspect_name = [&](const std::string& ratio) {
            if (ratio == "auto") return std::string(tr(AspectAuto));
            if (ratio == "16:9") return std::string(tr(AspectOriginal));
            return ratio;
        };
#ifndef __ANDROID__  // fullscreen phones have no adjustable output window
        // Window size applies to Windowed mode only; Borderless uses the display size.
        if (!settings.fullscreen) {
        setting_row(tr(WindowSize), tr(WindowResolutionHint), combo_width, scale, [&] {
            ImGui::SetNextItemWidth(combo_width);
            char shown[160];
            if (custom)
                std::snprintf(shown, sizeof shown, "%s (%u x %u)", tr(CustomWindowSize), settings.window_width, settings.window_height);
            else std::snprintf(shown, sizeof shown, "%s", name({settings.window_width, settings.window_height}).c_str());
            if (ImGui::BeginCombo("##size", shown)) {
                for (const auto& s : sizes) {
                    const bool chosen = !custom && s.width == settings.window_width && s.height == settings.window_height;
                    if (ImGui::Selectable(name(s).c_str(), chosen)) {
                        settings.window_width = s.width;
                        settings.window_height = s.height;
                        window_size_custom = false;
                        ::play(sfr::UiSound::confirm);
                    }
                    if (chosen) ImGui::SetItemDefaultFocus();
                }
                if (ImGui::Selectable(tr(CustomWindowSize), custom)) {
                    if (!custom) {
                        // The first time starts from the desktop size; later
                        // the last size typed comes back.
                        const bool remembered = custom_width != 0 && custom_height != 0;
                        settings.window_width = remembered ? custom_width : desktop_width;
                        settings.window_height = remembered ? custom_height : desktop_height;
                        window_size_custom = true;
                        ::play(sfr::UiSound::confirm);
                    }
                }
                if (custom) ImGui::SetItemDefaultFocus();
                ImGui::EndCombo();
            }
        });
        if (custom) {
            // Shown only for Custom: width and height, applied when the box is
            // left or Enter is pressed (a half-typed number is never used).
            const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
            const float separator = ImGui::CalcTextSize("x").x;
            const float box_width = (combo_width - separator - gap * 2) / 2;
            setting_row(tr(CustomWindowSizeRow), tr(CustomWindowSizeHint), combo_width, scale, [&] {
                const auto box = [&](const char* id, uint32_t& value, uint32_t& remembered) {
                    char text[8];
                    std::snprintf(text, sizeof text, "%u", value);
                    ImGui::SetNextItemWidth(box_width);
                    ImGui::InputText(id, text, sizeof text,
                                     ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_AutoSelectAll);
                    // Enter and leaving the box both end the edit.
                    if (ImGui::IsItemDeactivatedAfterEdit()) {
                        uint32_t parsed = 0;
                        if (sfr::parse_window_dimension(text, parsed)) value = parsed;
                    }
                    remembered = value;
                };
                box("##custom_width", settings.window_width, custom_width);
                ImGui::SameLine(0, gap);
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted("x");
                ImGui::SameLine(0, gap);
                box("##custom_height", settings.window_height, custom_height);
            });
        }
        }
#else
        (void)name;
        (void)custom;
#endif
        // Aspect and output resolution are independent choices.
        setting_row(tr(AspectModeLabel), tr(AspectModeHint), combo_width, scale, [&] {
            ImGui::SetNextItemWidth(combo_width);
            if (ImGui::BeginCombo("##aspect_ratio", aspect_name(settings.aspect_ratio).c_str())) {
                for (const auto& ratio : sfr::aspect_ratio_choices()) {
                    const bool chosen = ratio == settings.aspect_ratio;
                    if (ImGui::Selectable(aspect_name(ratio).c_str(), chosen)) {
                        settings.aspect_ratio = ratio;
                        ::play(sfr::UiSound::confirm);
                    }
                    if (chosen) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        });
        // The alignment only exists with Auto; with the original picture the
        // row is hidden and the stored choice is kept untouched.
        if (!original) {
            setting_row(tr(UiAlignLabel), tr(UiAlignHint), combo_width, scale, [&] {
                const bool center = settings.ui_align == "center";
                ImGui::SetNextItemWidth(combo_width);
                if (ImGui::BeginCombo("##ui_align", tr(center ? UiAlignCenter : UiAlignEdge))) {
                    for (const bool want_center : {false, true}) {
                        const bool chosen = want_center == center;
                        if (ImGui::Selectable(tr(want_center ? UiAlignCenter : UiAlignEdge), chosen)) {
                            settings.ui_align = want_center ? "center" : "edge";
                            ::play(sfr::UiSound::confirm);
                        }
                        if (chosen) ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
            });
        }
        settings_section(SectionRendering);
        setting_row(tr(VSync), tr(VSyncHint), switch_width, scale, [&] { toggle("##vsync", &settings.vsync); });
#ifdef _WIN32  // elsewhere the game always draws with Vulkan
        setting_row(tr(GraphicsBackendLabel), tr(GraphicsBackendHint), combo_width, scale, [&] {
            ImGui::SetNextItemWidth(combo_width);
            // Direct3D 11 (Issue #359) is for GPUs with neither driver.
            const char* const names[] = {"Vulkan", "D3D12", "Direct3D 11 (experimental)"};
            const int current = settings.d3d11 ? 2 : settings.vulkan ? 0 : 1;
            if (ImGui::BeginCombo("##graphics_backend", names[current])) {
                for (int choice = 0; choice < 3; ++choice) {
                    const bool chosen = current == choice;
                    if (ImGui::Selectable(names[choice], chosen)) {
                        settings.d3d11 = choice == 2;
                        if (choice < 2) settings.vulkan = choice == 0;
                        ::play(sfr::UiSound::confirm);
                    }
                    if (chosen) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        });
#endif
        // The resolution scale of the window (or display): 0.25x to 3.0x in
        // quarter steps, a percent of 25 to 300 in the settings.
        setting_row(tr(RenderResolution), tr(RenderResolutionHint), combo_width, scale, [&] {
            const auto& choices = sfr::resolution_scale_choices();
            const int last = int(choices.size()) - 1;
            int step = 0;
            for (int i = 0; i <= last; ++i)
                if (choices[size_t(i)] == settings.resolution_scale) step = i;
            const std::string shown = choices[size_t(step)] ? sfr::resolution_scale_label(choices[size_t(step)])
                                                            : std::string(tr(OriginalScale));
            ImGui::SetNextItemWidth(combo_width);
            bool moved = ImGui::SliderInt("##resolution_scale", &step, 0, last, shown.c_str(), ImGuiSliderFlags_AlwaysClamp);
            moved |= slider_steps(&step, 0, last, 1);
            if (moved) settings.resolution_scale = choices[size_t(std::clamp(step, 0, last))];
        });
        setting_row(tr(SharpScaling), tr(SharpScalingHint), switch_width, scale, [&] {
            toggle("##sharp_scaling", &settings.sharp_scaling);
        });
        // A combo of fixed choices: 0 is shown as `zero`, others as "<n>x".
        const auto choice_combo = [&](const char* id, uint32_t& value, std::initializer_list<uint32_t> choices, Text zero) {
            const auto label = [&](uint32_t v) { return v ? std::to_string(v) + "x" : std::string(tr(zero)); };
            ImGui::SetNextItemWidth(combo_width);
            if (ImGui::BeginCombo(id, label(value).c_str())) {
                for (const uint32_t choice : choices) {
                    const bool chosen = choice == value;
                    if (ImGui::Selectable(label(choice).c_str(), chosen)) {
                        value = choice;
                        ::play(sfr::UiSound::confirm);
                    }
                    if (chosen) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        };
        setting_row(tr(AnisotropyLabel), tr(AnisotropyHint), combo_width, scale, [&] {
            choice_combo("##anisotropy", settings.anisotropy, {0, 2, 4, 8, 16}, QualityOff);
        });
        setting_row(tr(ShadowScaleLabel), tr(ShadowScaleHint), combo_width, scale, [&] {
            choice_combo("##shadow_scale", settings.shadow_scale, {0, 1, 2, 4}, ShadowFollow);
        });
        setting_row(tr(MotionBlurLabel), tr(MotionBlurHint), switch_width, scale, [&] {
            toggle("##motion_blur", &settings.motion_blur);
        });
        setting_row(tr(SmoothMotion), tr(SmoothMotionHint), switch_width, scale, [&] {
            toggle("##smooth_motion", &settings.smooth_motion);
        });
        ImGui::Dummy(ImVec2(0, 10 * scale));
        if (ImGui::CollapsingHeader(tr(SectionPerformance))) performance_settings();
    }

    void sound_settings() {
        settings_section(SectionGameAudio);
        const float switch_width = ImGui::GetFrameHeight() * 1.9f;
        setting_row(tr(Sound), tr(SoundHint), switch_width, scale, [&] { toggle("##audio", &settings.audio); });
        const float slider_width = 300 * scale;
        ImGui::BeginDisabled(!settings.audio);
        setting_row(tr(Volume), nullptr, slider_width, scale, [&] {
            int volume = int(settings.volume);
            ImGui::SetNextItemWidth(slider_width);
            bool moved = ImGui::SliderInt("##volume", &volume, 0, 100, "%d%%");
            moved |= slider_steps(&volume, 0, 100, 5);
            if (moved) settings.volume = uint32_t(volume);
        });
        ImGui::EndDisabled();
        settings_section(SectionLauncherAudio);
        setting_row(tr(UiSoundsLabel), tr(UiSoundsHint), switch_width, scale, [&] {
            if (toggle("##ui", &settings.ui_sounds)) {
                ui_sounds.enabled = settings.ui_sounds;
                if (settings.ui_sounds) ::play(sfr::UiSound::toggle_on);
            }
        });
    }

    void general_settings() {
        settings_section(SectionLanguage);
        language_row();
        setting_row(tr(GameLanguageLabel), tr(GameLanguageHint), 220 * scale, scale, [&] {
            const char* current = tr(LanguageSystem);
            for (const auto& item : sfr::game_languages)
                if (item.code == settings.game_language) current = item.name;
            ImGui::SetNextItemWidth(220 * scale);
            if (ImGui::BeginCombo("##game_language", current)) {
                if (ImGui::Selectable(tr(LanguageSystem), settings.game_language == "auto"))
                    settings.game_language = "auto";
                for (const auto& item : sfr::game_languages) {
                    const bool selected = item.code == settings.game_language;
                    if (ImGui::Selectable(item.name, selected)) settings.game_language = item.code;
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        });
        setting_row(tr(VoiceLanguageLabel), tr(VoiceLanguageHint), 220 * scale, scale, [&] {
            static constexpr std::array<std::pair<const char*, const char*>, 2> voices{{
                {"en", "English"}, {"ja", "日本語"}}};
            const char* current = tr(VoiceFollowsGame);
            for (const auto& [code, name] : voices)
                if (settings.voice_language == code) current = name;
            ImGui::SetNextItemWidth(220 * scale);
            if (ImGui::BeginCombo("##voice_language", current)) {
                if (ImGui::Selectable(tr(VoiceFollowsGame), settings.voice_language == "auto"))
                    settings.voice_language = "auto";
                for (const auto& [code, name] : voices) {
                    const bool selected = settings.voice_language == code;
                    if (ImGui::Selectable(name, selected)) settings.voice_language = code;
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        });
        settings_section(SectionPlayback);
        const float switch_width = ImGui::GetFrameHeight() * 1.9f;
        setting_row(tr(SkipMovies), tr(SkipMoviesHint), switch_width, scale, [&] { toggle("##movies", &settings.skip_movies); });
        setting_row(tr(SkipLogos), tr(SkipLogosHint), switch_width, scale, [&] { toggle("##logos", &settings.skip_logos); });
        settings_section(SectionGameplay);
        setting_row(tr(SuperSonicBoard), tr(SuperSonicBoardHint), switch_width, scale,
                    [&] { toggle("##super_sonic_board", &settings.super_sonic_stay_on_board); });
        if (settings.super_sonic_stay_on_board)
            setting_row(tr(SuperSonicAllTypes), tr(SuperSonicAllTypesHint), switch_width, scale,
                        [&] { toggle("##super_sonic_all_types", &settings.super_sonic_all_types); });
        {
            // CPU difficulty (Issue #420): one of the four levels of cpu_difficulty.h.
            using sfr::cpu_difficulty::Level;
            const auto level_text = [](Level level) {
                switch (level) {
                case Level::newbie: return CpuNewbie;
                case Level::easy: return CpuEasy;
                case Level::hard: return CpuHard;
                default: return CpuNormal;
                }
            };
            const Level current = sfr::cpu_difficulty::from_environment(settings.cpu_difficulty.c_str());
            const float combo_width = 300 * scale;
            setting_row(tr(CpuDifficulty), tr(CpuDifficultyHint), combo_width, scale, [&] {
                ImGui::SetNextItemWidth(combo_width);
                if (ImGui::BeginCombo("##cpu_difficulty", tr(level_text(current)))) {
                    for (const Level level : sfr::cpu_difficulty::levels) {
                        const bool chosen = level == current;
                        if (ImGui::Selectable(tr(level_text(level)), chosen)) {
                            settings.cpu_difficulty = sfr::cpu_difficulty::name(level);
                            ::play(sfr::UiSound::confirm);
                        }
                        if (chosen) ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
            });
        }
        setting_row(tr(PlainRaceLoading), tr(PlainRaceLoadingHint), switch_width, scale,
                    [&] { toggle("##plain_race_loading", &settings.plain_race_loading); });
        settings_section(SectionOnline);
        setting_row(tr(OnlineLabel), tr(OnlineHint), switch_width, scale, [&] { toggle("##online", &settings.online); });
        if (settings.online) {
            setting_row(tr(OnlineHostLabel), tr(OnlineHostHint), switch_width, scale,
                        [&] { toggle("##online_host", &settings.online_host); });
            if (settings.online_host) {
                // What friends type, and the firewall question that decides
                // whether they can.
                if (!own_addresses_listed) {
                    own_addresses = sfr::local_ipv4_addresses();
                    own_addresses_listed = true;
                }
                std::string addresses;
                for (const auto& address : own_addresses) addresses += (addresses.empty() ? "" : ", ") + address;
                char line[256];
                std::snprintf(line, sizeof line, tr(OnlineFriendsEnter), addresses.c_str());
                ImGui::TextColored(own_addresses.empty() ? warning_text : cyan, "%s",
                                   own_addresses.empty() ? tr(OnlineNoAddress) : line);
#ifdef _WIN32
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + content_width);
                ImGui::TextColored(dim_text, "%s", wrapped(tr(OnlineFirewall), content_width).c_str());
                ImGui::PopTextWrapPos();
#endif
                ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y));
            } else {
                own_addresses_listed = false;  // listed again next time: the network may have changed
                const float test_width = (std::max)(ImGui::CalcTextSize(tr(OnlineTest)).x, ImGui::CalcTextSize(tr(OnlineTesting)).x) +
                                         ImGui::GetStyle().FramePadding.x * 4;
                const float server_width = 260 * scale + ImGui::GetStyle().ItemSpacing.x + test_width;
                setting_row(tr(OnlineServerLabel), tr(OnlineServerHint), server_width, scale, [&] {
                    char text[128] = {};
                    std::snprintf(text, sizeof text, "%s", settings.online_server.c_str());
                    ImGui::SetNextItemWidth(260 * scale);
                    if (ImGui::InputTextWithHint("##online_server", "192.168.1.10", text, sizeof text)) {
                        settings.online_server = text;
                        online_result.clear();  // it was about another address
                    }
                    ImGui::SameLine();
                    const bool checking = online_checking();
                    ImGui::BeginDisabled(checking);
                    if (ImGui::Button(tr(checking ? OnlineTesting : OnlineTest), ImVec2(test_width, 0)))
                        start_online_check(false);
                    ImGui::EndDisabled();
                });
                if (!online_result.empty()) {
                    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + content_width);
                    ImGui::TextColored(online_result_good ? cyan : warning_text, "%s",
                                       wrapped(online_result.c_str(), content_width).c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y));
                    // The answer may land below the panel's edge: shown once.
                    if (!online_result_shown) {
                        if (ImGui::GetCursorScreenPos().y > ImGui::GetWindowPos().y + ImGui::GetWindowHeight())
                            ImGui::SetScrollHereY(1.0f);
                        online_result_shown = true;
                    }
                }
            }
            setting_row(tr(OnlinePasswordLabel), tr(settings.online_host ? OnlinePasswordHostHint : OnlinePasswordHint),
                        260 * scale, scale, [&] {
                char text[sfr::online_password_limit + 1] = {};
                std::snprintf(text, sizeof text, "%s", settings.online_password.c_str());
                ImGui::SetNextItemWidth(260 * scale);
                // Masked; the launcher never logs it.
                if (ImGui::InputText("##online_password", text, sizeof text, ImGuiInputTextFlags_Password)) {
                    settings.online_password = text;
                    online_result.clear();  // it was about another password
                }
            });
            setting_row(tr(OnlineNameLabel), tr(OnlineNameHint), 260 * scale, scale, [&] {
                char text[16] = {};
                std::snprintf(text, sizeof text, "%s", settings.online_name.c_str());
                ImGui::SetNextItemWidth(260 * scale);
                // English letters, digits and signs: the game takes nothing
                // else in a gamertag (Issue #336).
                const auto ascii = [](ImGuiInputTextCallbackData* data) {
                    return data->EventChar < 0x20 || data->EventChar > 0x7E ? 1 : 0;
                };
                if (ImGui::InputTextWithHint("##online_name", "Player", text, sizeof text,
                                             ImGuiInputTextFlags_CallbackCharFilter, ascii))
                    settings.online_name = text;
            });
        }
#if defined(__linux__) && !defined(__ANDROID__)
        // The launcher's own application menu entry (Issue #365); not offered
        // inside an AppImage, Flatpak or Snap, which have their own.
        static const bool menu_offered = sfr::desktop_entry::available();
        if (menu_offered) {
            settings_section(SectionDesktop);
            setting_row(tr(AppMenuLabel), tr(AppMenuHint), switch_width, scale, [&] {
                if (toggle("##application_menu", &settings.application_menu)) {
                    sync_application_menu();
                    sfr::save_launcher_settings(settings_file, settings);
                }
            });
        }
#endif
        update_settings();
        settings_section(SectionReset);
        reset_settings();
    }

#if defined(__linux__) && !defined(__ANDROID__)
    // Writes, updates or removes the application menu entry as the setting
    // says (linux_desktop_entry.h): at start and when the switch changes.
    void sync_application_menu() {
        const auto result = sfr::desktop_entry::sync_launcher(settings.application_menu);
        std::fprintf(stderr, "APPLICATION_MENU wanted=%d entry=%s icon=%s\n", int(settings.application_menu),
                     sfr::desktop_entry::outcome_name(result.entry), sfr::desktop_entry::outcome_name(result.icon));
    }
#endif

    // ------------------------------------------------ controls
    // Two players' bindings; the four sets on the page are each player's
    // keys and the same player's pad (input_bindings.h).
    sfr::InputBindings bindings[2];
    bool bindings_read = false;
    int binding_set = 0;   // 0: 1P keys, 1: 1P pad, 2: 2P keys, 3: 2P pad
    // When F9 was last refused for a control (photo mode keeps it).
    std::chrono::steady_clock::time_point binding_photo_refused{};
    int capturing = -1;    // the action waiting for a press, or -1
    bool capture_frame = false;  // stays true through the frame that accepts a binding
    sfr::PadButtonCapture pad_capture;

    void read_bindings() {
        if (bindings_read) return;
        bindings_read = true;
        for (uint32_t player = 0; player < 2; ++player) {
            bindings[player] = sfr::default_bindings(player);
            sfr::read_keys(player ? settings.player2_keys : settings.player1_keys, bindings[player]);
            sfr::read_pad(player ? settings.player2_pad : settings.player1_pad, bindings[player]);
        }
    }
    void write_bindings() {
        settings.player1_keys = sfr::format_keys(bindings[0]);
        settings.player1_pad = sfr::format_pad(bindings[0]);
        settings.player2_keys = sfr::format_keys(bindings[1]);
        settings.player2_pad = sfr::format_pad(bindings[1]);
    }

    // What each control is called here: an Xbox pad's own names, because
    // that is what the game reads and what is printed on a pad.
    static const char* action_label(sfr::InputAction action) {
        static const std::array<std::array<const char*, 2>, sfr::input_action_count> names{{
            {"A", "A"}, {"B", "B"}, {"X", "X"}, {"Y", "Y"},
            {"LB", "LB"}, {"RB", "RB"}, {"LT", "LT"}, {"RT", "RT"},
            {"Start", "Start"}, {"Back", "Back"},
            {"Left stick press", "左搖桿按下"}, {"Right stick press", "右搖桿按下"},
            {"D-pad up", "十字鍵 上"}, {"D-pad down", "十字鍵 下"},
            {"D-pad left", "十字鍵 左"}, {"D-pad right", "十字鍵 右"},
            {"Left stick up", "左搖桿 上"}, {"Left stick down", "左搖桿 下"},
            {"Left stick left", "左搖桿 左"}, {"Left stick right", "左搖桿 右"},
            {"Right stick up", "右搖桿 上"}, {"Right stick down", "右搖桿 下"},
            {"Right stick left", "右搖桿 左"}, {"Right stick right", "右搖桿 右"}}};
        return names[size_t(action)][language];
    }

    // One row of the list: the control's name, and a button showing what it
    // is bound to. Choosing the button waits for a press.
    void binding_row(sfr::InputAction action, bool keys, sfr::InputBindings& player) {
        const float button_width = 200 * scale;
        const bool waiting = capturing == int(action);
        char shown[64];
        if (waiting) std::snprintf(shown, sizeof shown, "%s", tr(keys ? PressKey : PressButton));
        else if (keys) std::snprintf(shown, sizeof shown, "%s", player[action] ? sfr::key_name(player[action]).c_str() : tr(Unbound));
        else {
            const sfr::InputAction source = player.from(action);
            std::snprintf(shown, sizeof shown, "%s",
                          size_t(source) < sfr::input_action_count ? action_label(source) : tr(Unbound));
        }
        setting_row(action_label(action), nullptr, button_width, scale, [&] {
            char id[96];
            std::snprintf(id, sizeof id, "%s##bind%d", shown, int(action));
            if (ImGui::Button(id, ImVec2(button_width, 0))) {
                capturing = waiting ? -1 : int(action);
                if (!keys && capturing >= 0) pad_capture.reset(sfr::poll_pad_buttons());
            }
            focus_glow(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetStyle().FrameRounding,
                       focus_amount(ImGui::IsItemFocused() && nav_visible()), scale);
        });
    }

    // A menu cursor's smoothing (menu_cursor.h): the slider's first stop is
    // the game's own cursor, then 0..100.
    void cursor_smoothing_slider(const char* id, int32_t& value, float width) {
        int smoothing = std::clamp(value, -1, 100);
        char shown[32];
        if (smoothing >= 0) std::snprintf(shown, sizeof shown, "%d", smoothing);
        else std::snprintf(shown, sizeof shown, "%s", tr(CursorGameOwn));
        ImGui::SetNextItemWidth(width);
        bool moved = ImGui::SliderInt(id, &smoothing, -1, 100, shown);
        moved |= slider_steps(&smoothing, -1, 100, 1);
        if (moved) value = std::clamp(smoothing, -1, 100);
    }

    // What each of the game's Kinect moves is on the player's controller and
    // keyboard (or, on a phone, the touch controls), with their bindings
    // (Issue #284; control_prompts.h), and the switch for the prompts drawn
    // under the game's pose figures.
    bool gestures_open = true;
    int gestures_player = 0;
    void gesture_list(const std::vector<sfr::PadDevice>& pads) {
        collapsible_section(SectionGestures, gestures_open);
        if (!gestures_open) return;
        ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
        ImGui::PushTextWrapPos(content_width);
        ImGui::TextUnformatted(wrapped(tr(GesturesHint), room_to(content_width)).c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 4 * scale));
        const float switch_width = ImGui::GetFrameHeight() * 1.9f;
        setting_row(tr(ButtonPrompts), tr(ButtonPromptsHint), switch_width, scale,
                    [&] { toggle("##button_prompts", &settings.button_prompts); });
#if defined(__ANDROID__) || defined(SFR_IOS)
        // One phone, one pair of hands: the touch controls are the first player's.
        const bool touch = settings.touch_controls;
        gestures_player = 0;
#else
        const bool touch = false;
        if (settings.player2_device != "off") {
            const float combo_width = 300 * scale;
            setting_row(tr(GesturesOf), nullptr, combo_width, scale, [&] {
                const Text names[2] = {PlayerOneDevice, PlayerTwoDevice};
                ImGui::SetNextItemWidth(combo_width);
                if (ImGui::BeginCombo("##gestures_player", tr(names[gestures_player]))) {
                    for (int player = 0; player < 2; ++player)
                        if (ImGui::Selectable(tr(names[player]), player == gestures_player)) {
                            gestures_player = player;
                            ::play(sfr::UiSound::confirm);
                        }
                    ImGui::EndCombo();
                }
            });
        } else {
            gestures_player = 0;
        }
#endif
        const sfr::InputBindings& player = bindings[gestures_player];
        // A PlayStation pad's shapes when that is the player's controller.
        const std::string& chosen = gestures_player ? settings.player2_gamepad : settings.player1_gamepad;
        const uint64_t selected = sfr::pad_with_name(chosen, pads);
        const sfr::PadDevice* pad = nullptr;
        for (const sfr::PadDevice& device : pads)
            if (device.id == selected) pad = &device;
        if (!pad && chosen.empty() && pads.size() > size_t(gestures_player)) pad = &pads[size_t(gestures_player)];
        const auto sony = [](const std::string& name) {
            for (const char* word : {"PlayStation", "DualSense", "DualShock", "DUALSHOCK", "PS3", "PS4", "PS5"})
                if (name.find(word) != std::string::npos) return true;
            return false;
        };
        const auto pad_glyphs = pad && sony(pad->name) ? sfr::prompts::Glyphs::playstation : sfr::prompts::Glyphs::xbox;
        const auto other_glyphs = touch ? sfr::prompts::Glyphs::touch : sfr::prompts::Glyphs::keyboard;
        const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
        if (ImGui::BeginTable("##gestures", 3, flags, ImVec2(content_width, 0))) {
            ImGui::TableSetupColumn(tr(GestureMove), ImGuiTableColumnFlags_WidthStretch, 0.46f);
            ImGui::TableSetupColumn(tr(touch ? GestureTouch : GestureController), ImGuiTableColumnFlags_WidthStretch, 0.27f);
            ImGui::TableSetupColumn(tr(touch ? GestureController : GestureKeyboard), ImGuiTableColumnFlags_WidthStretch, 0.27f);
            ImGui::PushStyleColor(ImGuiCol_Text, cyan);
            ImGui::TableHeadersRow();
            ImGui::PopStyleColor();
            const auto cell = [&](const std::string& text) {
                ImGui::TableNextColumn();
                if (text.empty()) {
                    ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
                    ImGui::TextUnformatted("-");
                    ImGui::PopStyleColor();
                    return;
                }
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(wrapped(text.c_str(), room()).c_str());
                ImGui::PopTextWrapPos();
            };
            for (size_t index = 0; index < sfr::prompts::action_count; ++index) {
                const auto action = sfr::prompts::Action(index);
                ImGui::TableNextRow();
                cell(sfr::prompts::action_name(action, language));
                const std::string first = sfr::prompts::prompt_text(action, touch ? other_glyphs : pad_glyphs, player, language);
                const std::string second = sfr::prompts::prompt_text(action, touch ? pad_glyphs : other_glyphs, player, language);
                cell(first);
                cell(second);
            }
            ImGui::EndTable();
        }
        ImGui::Dummy(ImVec2(0, 6 * scale));
    }

    // Each touch control on its own (Issue #443, touch_options.h): shown or
    // hidden, and with or without its name. Folded until opened, so the
    // Touch section stays a few rows; one row a control, two switches.
    bool touch_buttons_open = false;
    void touch_button_list() {
        collapsible_section(SectionTouchButtons, touch_buttons_open);
        if (!touch_buttons_open) return;
        ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
        ImGui::PushTextWrapPos(content_width);
        ImGui::TextUnformatted(wrapped(tr(TouchButtonsHint), room_to(content_width)).c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 4 * scale));
        // The order a player reads the screen in: the sticks, the diamond,
        // the shoulders and triggers, START. The index is the circle's
        // (TouchControls::Button, touch_options::names).
        struct Row { size_t circle; const char* name; Text role; };
        static constexpr Row rows[] = {
            {0, "LS", TouchRoleStick}, {10, "RS", TouchRoleRightStick}, {1, "A", TouchRoleA}, {2, "B", TouchRoleB},
            {3, "X", TouchRoleX}, {4, "Y", TouchRoleY}, {7, "LB", TouchRoleLb}, {8, "RB", TouchRoleRb},
            {9, "LT", TouchRoleLt}, {5, "RT", TouchRoleRt}, {6, "START", TouchRoleStart}};
        static_assert(std::size(rows) == sfr::touch_options::names.size());
        const float switch_width = ImGui::GetFrameHeight() * 1.9f;
        const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
        if (!ImGui::BeginTable("##touch_buttons", 3, flags, ImVec2(content_width, 0))) return;
        ImGui::TableSetupColumn(tr(TouchButtonColumn), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr(TouchShownColumn), ImGuiTableColumnFlags_WidthFixed, switch_width + 24 * scale);
        ImGui::TableSetupColumn(tr(TouchNameColumn), ImGuiTableColumnFlags_WidthFixed, switch_width + 24 * scale);
        ImGui::PushStyleColor(ImGuiCol_Text, cyan);
        ImGui::TableHeadersRow();
        ImGui::PopStyleColor();
        // A switch for one bit of a mask that is set when the switch is off.
        const auto bit_switch = [&](const char* id, uint32_t& off_mask, uint32_t bit) {
            bool on = (off_mask & bit) == 0;
            if (toggle(id, &on)) off_mask = on ? off_mask & ~bit : off_mask | bit;
            focus_glow(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetFrameHeight() * 0.5f,
                       focus_amount(ImGui::IsItemFocused() && nav_visible()), scale);
        };
        for (const Row& row : rows) {
            const uint32_t bit = 1u << row.circle;
            ImGui::PushID(int(row.circle));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(row.name);
            ImGui::SameLine(0, 12 * scale);
            ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
            ImGui::TextUnformatted(tr(row.role));
            ImGui::PopStyleColor();
            ImGui::TableNextColumn();
            bit_switch("##shown", settings.touch_hidden, bit);
            ImGui::TableNextColumn();
            // A hidden control has no name to show, nor does any with every
            // name off.
            ImGui::BeginDisabled((settings.touch_hidden & bit) != 0 || !settings.touch_labels);
            bit_switch("##named", settings.touch_unnamed, bit);
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
        ImGui::Dummy(ImVec2(0, 6 * scale));
    }

    // Where each touch control sits and how big it is (Issue #443,
    // touch_layout.h): a picture of the game's screen with the controls on
    // it, in the shape the game will have. A finger (or the mouse) drags a
    // control; the one touched last is chosen, and the size slider and Reset
    // act on it. Folded until opened.
    bool touch_layout_open = false;
    int touch_layout_choice = -1;  // the chosen circle, -1 for none
    bool touch_layout_dragging = false;
    ImVec2 touch_layout_grab{};  // the chosen centre minus the finger, in pixels
    void touch_layout_editor() {
        namespace layout = sfr::touch_layout;
        collapsible_section(SectionTouchLayout, touch_layout_open);
        if (!touch_layout_open) return;
        ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
        ImGui::PushTextWrapPos(content_width);
        ImGui::TextUnformatted(wrapped(tr(TouchLayoutHint), room_to(content_width)).c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 4 * scale));
        // The game's shape: the screen's with Aspect Ratio Auto, else 16:9.
        const ImGuiIO& io = ImGui::GetIO();
        const ImVec2 display = io.DisplaySize;
        const float aspect = settings.aspect_ratio == "auto" && display.y > 0.0f && display.x > display.y
                                 ? std::clamp(display.x / display.y, 1.0f, 4.0f)
                                 : layout::default_aspect;
        float width = content_width, height = width / aspect;
        if (const float most = display.y * 0.42f; height > most) {
            height = most;
            width = height * aspect;
        }
        const ImVec2 top = ImGui::GetCursorScreenPos();
        const ImVec2 origin(top.x + (content_width - width) * 0.5f, top.y);
        const ImVec2 end(origin.x + width, origin.y + height);
        ImGui::SetCursorScreenPos(origin);
        ImGui::InvisibleButton("##touch_layout", ImVec2(width, height));
        const bool active = ImGui::IsItemActive();
        // Held, the finger drags a control and does not scroll the page
        // (touch_drag_scroll leaves a widget that takes the arrows alone).
        if (active) GImGui->ActiveIdUsingNavDirMask = ~0u;
        const auto shown = [&](size_t circle) { return (settings.touch_hidden & (1u << circle)) == 0; };
        const auto at = [&](size_t circle) { return layout::resolve(circle, settings.touch_layout.places[circle], aspect); };
        const auto screen = [&](float x, float y) { return ImVec2(origin.x + x * width, origin.y + y * height); };
        if (touch_layout_choice >= 0 && !shown(size_t(touch_layout_choice))) touch_layout_choice = -1;
        if (ImGui::IsItemActivated()) {
            // The control under the finger: the nearest centre, in radii,
            // within the slack the game gives a touch. Controls put on top
            // of each other: touching inside the stack again chooses the next
            // one there, so a covered control can still be chosen.
            touch_layout_dragging = false;
            const int previous = touch_layout_choice;
            touch_layout_choice = -1;
            std::vector<std::pair<float, int>> under;  // (radii from the centre, circle)
            for (size_t i = 0; i < layout::count; ++i) {
                if (!shown(i)) continue;
                const auto [x, y, r] = at(i);
                const ImVec2 c = screen(x, y);
                const float by = std::hypot(io.MousePos.x - c.x, io.MousePos.y - c.y) / (r * height);
                if (by <= layout::touch_slack) under.emplace_back(by, int(i));
            }
            std::sort(under.begin(), under.end());
            if (!under.empty()) touch_layout_choice = under.front().second;
            // The stack: the circles the finger is inside (not just near).
            const size_t stack = size_t(std::count_if(under.begin(), under.end(), [](const auto& c) { return c.first <= 1.0f; }));
            for (size_t k = 0; stack > 1 && k < stack; ++k)
                if (under[k].second == previous) {
                    touch_layout_choice = under[(k + 1) % stack].second;
                    break;
                }
            if (touch_layout_choice >= 0) {
                const auto [x, y, r] = at(size_t(touch_layout_choice));
                const ImVec2 c = screen(x, y);
                touch_layout_grab = ImVec2(c.x - io.MousePos.x, c.y - io.MousePos.y);
                ::play(sfr::UiSound::move);
            }
        }
        if (!active) touch_layout_dragging = false;
        else if (touch_layout_choice >= 0 && (touch_layout_dragging || ImGui::IsMouseDragging(ImGuiMouseButton_Left, 6 * scale))) {
            // A tap only chooses; a drag past a few pixels moves.
            touch_layout_dragging = true;
            const size_t c = size_t(touch_layout_choice);
            const auto& place = settings.touch_layout.places[c];
            const float size = place ? place->scale : 1.0f;
            settings.touch_layout.places[c] =
                layout::place_at(c, (io.MousePos.x + touch_layout_grab.x - origin.x) / width,
                                 (io.MousePos.y + touch_layout_grab.y - origin.y) / height, size, aspect);
        }
        // The picture: a dark screen, the stick's side in a race, the controls
        // in the game's colours (blit.hlsl) with their names.
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilledMultiColor(origin, end, IM_COL32(30, 56, 104, 255), IM_COL32(30, 56, 104, 255), IM_COL32(8, 16, 38, 255),
                                      IM_COL32(8, 16, 38, 255));
        draw->PushClipRect(origin, end, true);
        if (shown(0)) {
            const auto [from, to] = layout::race_stick_area(settings.touch_layout.places[0], aspect);
            draw->AddRectFilled(screen(from, 0.0f), screen(to, 1.0f), IM_COL32(255, 255, 255, 16));
            const char* label = tr(TouchLayoutStickArea);
            const float label_x = from == 0.0f ? screen(from, 0.0f).x + 8 * scale
                                               : screen(to, 0.0f).x - ImGui::CalcTextSize(label).x - 8 * scale;
            draw->AddText(ImVec2(label_x, origin.y + height * 0.2f), color(dim_text, 0.8f), label);
        }
        static constexpr const char* names[layout::count] = {"LS", "A", "B", "X", "Y", "RT", "START", "LB", "RB", "LT", "RS"};
        static constexpr ImU32 colours[layout::count] = {
            IM_COL32(255, 255, 255, 255), IM_COL32(64, 217, 77, 255), IM_COL32(242, 64, 64, 255), IM_COL32(64, 128, 255, 255),
            IM_COL32(255, 217, 51, 255), IM_COL32(191, 191, 191, 255), IM_COL32(255, 255, 255, 255), IM_COL32(255, 140, 38, 255),
            IM_COL32(255, 140, 38, 255), IM_COL32(191, 191, 191, 255), IM_COL32(89, 230, 255, 255)};
        const auto with_alpha = [](ImU32 colour, int alpha) { return (colour & ~IM_COL32_A_MASK) | (ImU32(alpha) << IM_COL32_A_SHIFT); };
        ImFont* font = ImGui::GetFont();
        for (size_t i = 0; i < layout::count; ++i) {
            if (!shown(i)) continue;
            const auto [x, y, r] = at(i);
            const ImVec2 c = screen(x, y);
            const float radius = r * height;
            const bool chosen = int(i) == touch_layout_choice;
            draw->AddCircleFilled(c, radius, with_alpha(colours[i], chosen ? 110 : 60));
            draw->AddCircle(c, radius, with_alpha(colours[i], 220), 0, (chosen ? 3.0f : 1.5f) * scale);
            if (i == 0 || i == 10) draw->AddCircleFilled(c, radius * 0.45f, IM_COL32(255, 255, 255, 80));  // the knob
            if (chosen) draw->AddCircle(c, radius + 5 * scale, color(cyan, 0.95f), 0, 2.5f * scale);
            const float size = (std::min)(ImGui::GetFontSize(), radius * (names[i][1] && names[i][2] ? 0.55f : 0.95f));
            const ImVec2 text = font->CalcTextSizeA(size, FLT_MAX, 0.0f, names[i]);
            draw->AddText(font, size, ImVec2(c.x - text.x * 0.5f, c.y - text.y * 0.5f), IM_COL32(255, 255, 255, 235), names[i]);
        }
        draw->PopClipRect();
        draw->AddRect(origin, end, color(cyan, 0.55f), 0.0f, 0, 1.5f * scale);
        ImGui::SetCursorScreenPos(ImVec2(top.x, end.y));
        ImGui::Dummy(ImVec2(0, 8 * scale));
        // The chosen control's size, and the resets.
        if (touch_layout_choice < 0) {
            ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
            ImGui::TextUnformatted(tr(TouchLayoutPick));
            ImGui::PopStyleColor();
        } else {
            const size_t c = size_t(touch_layout_choice);
            char label[64];
            std::snprintf(label, sizeof label, tr(TouchLayoutSize), names[c]);
            const float slider_width = 300 * scale;
            setting_row(label, nullptr, slider_width, scale, [&] {
                const auto& place = settings.touch_layout.places[c];
                const int low = int(std::ceil(layout::min_scale_of(c) * 100.0f - 0.001f)), high = int(layout::max_scale * 100.0f);
                int percent = std::clamp(int(std::lround((place ? place->scale : 1.0f) * 100.0f)), low, high);
                ImGui::SetNextItemWidth(slider_width);
                bool moved = ImGui::SliderInt("##touch_size", &percent, low, high, "%d%%", ImGuiSliderFlags_AlwaysClamp);
                moved |= slider_steps(&percent, low, high, 5);
                if (moved) {
                    const auto [x, y, r] = at(c);
                    settings.touch_layout.places[c] = layout::place_at(c, x, y, float(percent) / 100.0f, aspect);
                }
            });
            ImGui::BeginDisabled(!settings.touch_layout.places[c]);
            if (small_button(tr(TouchLayoutReset), scale)) settings.touch_layout.places[c].reset();
            ImGui::EndDisabled();
            ImGui::SameLine(0, 12 * scale);
        }
        ImGui::BeginDisabled(settings.touch_layout.empty());
        if (small_button(tr(TouchLayoutResetAll), scale)) settings.touch_layout = {};
        ImGui::EndDisabled();
        ImGui::Dummy(ImVec2(0, 6 * scale));
    }

    void controls_settings() {
#if defined(__ANDROID__) || defined(SFR_IOS)
        settings_section(SectionTouch);
        const float switch_width = ImGui::GetFrameHeight() * 1.9f;
        setting_row(tr(TouchLabel), tr(TouchHint), switch_width, scale, [&] { toggle("##touch", &settings.touch_controls); });
        setting_row(tr(TouchNames), tr(TouchNamesHint), switch_width, scale, [&] { toggle("##touch_names", &settings.touch_labels); });
        setting_row(tr(TiltLabel), tr(TiltHint), switch_width, scale, [&] { toggle("##tilt", &settings.tilt); });
        setting_row(tr(TiltLeanLabel), tr(TiltLeanHint), switch_width, scale, [&] { toggle("##tilt_lean", &settings.tilt_lean); });
        touch_button_list();
        touch_layout_editor();
#endif
        read_bindings();
        const float combo_width = 300 * scale;
        const auto choice = [&](const char* id, Text label, Text hint, std::string& value,
                                std::initializer_list<std::pair<const char*, Text>> options) {
            setting_row(tr(label), hint == TextCount ? nullptr : tr(hint), combo_width, scale, [&] {
                const char* shown = options.begin()->second ? tr(options.begin()->second) : "";
                for (const auto& [name, text] : options)
                    if (value == name) shown = tr(text);
                ImGui::SetNextItemWidth(combo_width);
                if (ImGui::BeginCombo(id, shown)) {
                    for (const auto& [name, text] : options) {
                        const bool chosen = value == name;
                        if (ImGui::Selectable(tr(text), chosen)) {
                            value = name;
                            ::play(sfr::UiSound::confirm);
                        }
                        if (chosen) ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
            });
        };
        // Which controller each player holds, by name. The list is what is
        // plugged in now, and a name chosen earlier stays on the list even
        // while its controller is away, so unplugging it does not silently
        // choose another.
        const auto pads = sfr::connected_pads();
        const auto gamepad_row = [&](const char* id, Text label, std::string& chosen, bool enabled) {
            ImGui::BeginDisabled(!enabled);
            setting_row(tr(label), tr(GamepadHint), combo_width, scale, [&] {
                char shown[160];
                const uint64_t selected = sfr::pad_with_name(chosen, pads);
                const auto device = std::find_if(pads.begin(), pads.end(),
                                                [&](const sfr::PadDevice& pad) { return pad.id == selected; });
                const bool here = device != pads.end();
                if (chosen.empty()) std::snprintf(shown, sizeof shown, "%s", tr(GamepadAutomatic));
                else if (here) std::snprintf(shown, sizeof shown, "%s", device->name.c_str());
                else std::snprintf(shown, sizeof shown, "%s (%s)", chosen.c_str(), tr(GamepadMissing));
                ImGui::SetNextItemWidth(combo_width);
                if (ImGui::BeginCombo(id, shown)) {
                    if (ImGui::Selectable(tr(GamepadAutomatic), chosen.empty())) {
                        chosen.clear();
                        ::play(sfr::UiSound::confirm);
                    }
                    for (const sfr::PadDevice& pad : pads) {
                        ImGui::PushID(int(pad.id));
                        if (ImGui::Selectable(pad.name.c_str(), pad.id == selected)) {
                            chosen = pad.identity.empty() ? pad.name : pad.identity;
                            ::play(sfr::UiSound::confirm);
                        }
                        ImGui::PopID();
                    }
                    if (!chosen.empty() && !here && ImGui::Selectable(shown, true)) {}
                    ImGui::EndCombo();
                }
            });
            ImGui::EndDisabled();
        };
        // How a pad swims in a race (RaceSwim): the No Kinect Patch's unless
        // the earlier stroke on every frame is chosen.
        choice("##pad_swimming", PadSwimming, PadSwimmingHint, settings.pad_swimming,
               {{"no_kinect_patch", PadSwimmingNkp}, {"original", PadSwimmingOriginal}});
        settings_section(SectionPlayer1);
        choice("##p1device", PlayerOneDevice, PlayerOneDeviceHint, settings.player1_device,
               {{"both", DeviceBoth}, {"gamepad", DeviceGamepad}, {"keyboard", DeviceKeyboard}});
        gamepad_row("##p1gamepad", PlayerOneGamepad, settings.player1_gamepad, settings.player1_device != "keyboard");
        // knuckleslee's mouse cursor smoothing (PR #467; menu_cursor.h): the
        // slider's first stop is the game's own easing.
        setting_row(tr(MouseCursor), tr(MouseCursorHint), combo_width, scale,
                    [&] { cursor_smoothing_slider("##mouse_cursor", settings.mouse_cursor_smoothing, combo_width); });
        settings_section(SectionPlayer2);
        choice("##p2device", PlayerTwoDevice, PlayerTwoDeviceHint, settings.player2_device,
               {{"gamepad", DeviceGamepad}, {"keyboard", DeviceKeyboard}, {"off", DeviceOff}});
        gamepad_row("##p2gamepad", PlayerTwoGamepad, settings.player2_gamepad, settings.player2_device == "gamepad");
        gesture_list(pads);
        settings_section(SectionBindings);

        // Which set the list below changes.
        setting_row(tr(BindingSet), tr(BindingSetHint), combo_width, scale, [&] {
            const Text labels[4] = {SetOneKeyboard, SetOnePad, SetTwoKeyboard, SetTwoPad};
            ImGui::SetNextItemWidth(combo_width);
            if (ImGui::BeginCombo("##bindingset", tr(labels[binding_set]))) {
                for (int index = 0; index < 4; ++index) {
                    if (ImGui::Selectable(tr(labels[index]), index == binding_set)) {
                        binding_set = index;
                        capturing = -1;
                        ::play(sfr::UiSound::confirm);
                    }
                    if (index == binding_set) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        });
        const bool keys = binding_set % 2 == 0;
        sfr::InputBindings& player = bindings[binding_set / 2];
        ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
        ImGui::PushTextWrapPos(content_width);
        // F9 refused (photo mode keeps it) shows why for a moment.
        const bool photo_refused =
            keys && std::chrono::steady_clock::now() - binding_photo_refused < std::chrono::seconds(3);
        ImGui::TextUnformatted(
            wrapped(tr(photo_refused ? BindingPhotoKey : keys ? BindingsHint : SticksFixed), room_to(content_width)).c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 6 * scale));

        // A pad's sticks are positions rather than presses, so only the
        // buttons are offered for one.
        const size_t listed = keys ? sfr::input_action_count : size_t(sfr::InputAction::left_stick_up);
        for (size_t index = 0; index < listed; ++index) binding_row(sfr::InputAction(index), keys, player);

        if (small_button(tr(ResetBindings), scale)) {
            const sfr::InputBindings fresh = sfr::default_bindings(uint32_t(binding_set / 2));
            if (keys) player.key = fresh.key;
            else player.source = fresh.source;
            capturing = -1;
        }
        // A press while one is waiting binds it. Nav is off meanwhile, so
        // that the same press does not also move the focus.
        if (capture_frame && capturing >= 0 && capturing < int(sfr::input_action_count)) {
            const sfr::InputAction action = sfr::InputAction(capturing);
            if (keys) {
                if (const int key = captured_key()) {
                    // Photo mode's F9, while it is on, is refused.
                    const bool photo = settings.photo_mode && key == sfr::photo_mode_key;
                    if (photo) binding_photo_refused = std::chrono::steady_clock::now();
                    else player[action] = key;
                    capturing = -1;
                    ::play(photo ? sfr::UiSound::error : sfr::UiSound::confirm);
                }
            } else if (const auto source = pad_capture.update(sfr::poll_pad_buttons())) {
                player.from(action) = *source;
                capturing = -1;
                ::play(sfr::UiSound::confirm);
            }
        }
#if !defined(__ANDROID__) && !defined(SFR_IOS)
        screenshot_settings();
#endif
        write_bindings();
    }

#if !defined(__ANDROID__) && !defined(SFR_IOS)
    // Screenshots (screenshot.h; knuckleslee's, PR #467): the key, the pad's
    // Share button where the game reads it, the format and the folder. A
    // key a player's controls use is refused: the game would see both.
    static constexpr int capturing_screenshot_key = 1000;
    std::chrono::steady_clock::time_point screenshot_key_refused{};
    bool screenshot_refused_for_photo = false;
    void screenshot_settings() {
        settings_section(SectionScreenshots);
        ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
        ImGui::PushTextWrapPos(content_width);
        ImGui::TextUnformatted(wrapped(tr(ScreenshotsHint), room_to(content_width)).c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 4 * scale));
        const float button_width = 200 * scale;
        const bool waiting = capturing == capturing_screenshot_key;
        const bool just_refused = std::chrono::steady_clock::now() - screenshot_key_refused < std::chrono::seconds(3);
        const bool refused = just_refused || sfr::screenshot_key_taken(settings);
        // Why: a player's control has it, or photo mode's F9.
        const bool for_photo = just_refused ? screenshot_refused_for_photo
                                            : sfr::screenshot_key_is_photo_key(settings) &&
                                                  !sfr::controls_use_key(settings, settings.screenshot_key);
        setting_row(tr(ScreenshotKey), tr(!refused ? ScreenshotKeyHint : for_photo ? ScreenshotKeyPhoto : ScreenshotKeyTaken),
                    button_width, scale, [&] {
            char id[96];
            std::snprintf(id, sizeof id, "%s##screenshot_key",
                          waiting ? tr(PressKey)
                                  : settings.screenshot_key ? sfr::key_name(settings.screenshot_key).c_str() : tr(Unbound));
            if (ImGui::Button(id, ImVec2(button_width, 0))) capturing = waiting ? -1 : capturing_screenshot_key;
            focus_glow(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetStyle().FrameRounding,
                       focus_amount(ImGui::IsItemFocused() && nav_visible()), scale);
        });
        if (settings.screenshot_key && small_button(tr(Clear), scale)) {
            settings.screenshot_key = 0;
            capturing = -1;
        }
        ImGui::Dummy(ImVec2(0, 6 * scale));
        if (capture_frame && waiting)
            if (const int key = captured_key()) {
                bool used = false;
                for (const auto& player : bindings)
                    for (size_t action = 0; action < sfr::input_action_count; ++action)
                        used |= player[sfr::InputAction(action)] == key;
                const bool photo = !used && settings.photo_mode && key == sfr::photo_mode_key;
                if (used || photo) {
                    screenshot_key_refused = std::chrono::steady_clock::now();
                    screenshot_refused_for_photo = photo;
                    ::play(sfr::UiSound::error);
                } else {
                    settings.screenshot_key = key;
                    ::play(sfr::UiSound::confirm);
                }
                capturing = -1;
            }
#ifndef _WIN32
        // Windows reads pads through XInput, which has no Share button (the
        // Game Bar takes it); elsewhere SDL reads it.
        const float switch_width = ImGui::GetFrameHeight() * 1.9f;
        setting_row(tr(ScreenshotPad), tr(ScreenshotPadHint), switch_width, scale,
                    [&] { toggle("##screenshot_pad", &settings.screenshot_pad); });
#endif
        setting_row(tr(ScreenshotFormat), tr(ScreenshotFormatHint), button_width, scale, [&] {
            ImGui::SetNextItemWidth(button_width);
            const bool is_jpeg = settings.screenshot_format == "jpeg";
            if (ImGui::BeginCombo("##screenshot_format", is_jpeg ? "JPEG" : "PNG")) {
                for (const char* name : {"png", "jpeg"}) {
                    const bool chosen = settings.screenshot_format == name;
                    if (ImGui::Selectable(std::string_view(name) == "png" ? "PNG" : "JPEG", chosen)) {
                        settings.screenshot_format = name;
                        ::play(sfr::UiSound::confirm);
                    }
                    if (chosen) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        });
        // Photo mode (photo_mode.h; knuckleslee's, PR #467): off unless chosen.
        // F9 kept by a player's controls: they keep it, and photo mode stays off.
        setting_row(tr(PhotoMode), tr(sfr::photo_key_taken(settings) ? PhotoKeyTaken : PhotoModeHint),
                    ImGui::GetFrameHeight() * 1.9f, scale,
                    [&] { toggle("##photo_mode", &settings.photo_mode); });
        ImGui::Dummy(ImVec2(0, 6 * scale));
        ImGui::PushID("screenshot_directory");
        ImGui::PushFont(fonts.heading);
        ImGui::TextUnformatted(tr(ScreenshotFolder));
        ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
        ImGui::TextWrapped("%s", wrapped(tr(ScreenshotFolderHint), room()).c_str());
        ImGui::PopStyleColor();
        const std::string fallback = sfr::screenshot::default_directory();
        const fs::path shots = settings.screenshot_directory.empty()
            ? fs::path(std::u8string(fallback.begin(), fallback.end()))
            : settings.screenshot_directory.is_absolute() ? settings.screenshot_directory
                                                          : (directory / settings.screenshot_directory).lexically_normal();
        const float browse_width = ImGui::CalcTextSize(tr(Browse)).x + ImGui::GetStyle().FramePadding.x * 2;
        ImGui::SetNextItemWidth(content_width - browse_width - ImGui::GetStyle().ItemSpacing.x);
        char buffer[1024]{};
        utf8(settings.screenshot_directory).copy(buffer, sizeof buffer - 1);
        if (ImGui::InputTextWithHint("##path", fallback.c_str(), buffer, sizeof buffer))
            settings.screenshot_directory = fs::path(std::u8string(buffer, buffer + std::strlen(buffer)));
        focus_glow(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetStyle().FrameRounding,
                   focus_amount(ImGui::IsItemFocused() && nav_visible()), scale);
        ImGui::SameLine();
        if (small_button(tr(Browse), scale))
            if (auto chosen = sfr::launcher::pick_path(shots, true)) settings.screenshot_directory = *chosen;
        if (small_button(tr(SaveDefault), scale)) settings.screenshot_directory.clear();
        ImGui::SameLine();
        if (small_button(tr(SaveOpen), scale) && !shots.empty()) {
            std::error_code error;
            fs::create_directories(shots, error);
            sfr::launcher::open_url(utf8(shots).c_str());
        }
        ImGui::Dummy(ImVec2(0, 10 * scale));
        ImGui::PopID();
    }
#endif

    // ------------------------------------------------ mods (mod_loader.h)
    sfr::ModList mod_list;
    bool mods_read = false;

    void mods_settings() {
        if (!mods_read) {
            std::error_code error;
            fs::create_directories(directory / "mods", error);
            mod_list = sfr::scan_mods(directory);
            mods_read = true;
        }
        settings_section(SectionMods);
        ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
        ImGui::TextWrapped("%s", wrapped(tr(ModsHint), room()).c_str());
        ImGui::TextWrapped("%s", utf8(mod_list.folder).c_str());
        ImGui::PopStyleColor();
        if (small_button(tr(ModsRefresh), scale)) mods_read = false;
#ifndef __ANDROID__
        ImGui::SameLine();
        if (small_button(tr(ModsOpenFolder), scale)) sfr::launcher::open_url(utf8(mod_list.folder).c_str());
#endif
        if (mod_list.external) {
            ImGui::TextWrapped("%s", wrapped(tr(ModsExternal), room()).c_str());
            ImGui::TextWrapped("%s", utf8(mod_list.external_db).c_str());
            return;
        }
        if (mod_list.mods.empty()) {
            ImGui::TextWrapped("%s", tr(ModsEmpty));
            return;
        }
        bool changed = false;
        const float switch_width = ImGui::GetFrameHeight() * 1.9f;
        for (size_t i = 0; i < mod_list.mods.size(); ++i) {
            auto& mod = mod_list.mods[i];
            std::string hint = mod.author;
            if (!mod.version.empty()) hint += (hint.empty() ? "" : "  ") + std::string("v") + mod.version;
            if (!mod.description.empty()) hint += (hint.empty() ? "" : "\n") + mod.description;
            ImGui::PushID(int(i));
            setting_row(mod.title.c_str(), hint.c_str(), switch_width + 150 * scale, scale, [&] {
                if (toggle("##enabled", &mod.enabled)) changed = true;
                ImGui::SameLine();
                ImGui::BeginDisabled(i == 0);
                if (small_button(tr(MoveUp), scale)) {
                    std::swap(mod_list.mods[i], mod_list.mods[i - 1]);
                    changed = true;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(i + 1 == mod_list.mods.size());
                if (small_button(tr(MoveDown), scale)) {
                    std::swap(mod_list.mods[i], mod_list.mods[i + 1]);
                    changed = true;
                }
                ImGui::EndDisabled();
            });
            ImGui::PopID();
        }
        if (changed) sfr::save_mods(directory, mod_list);
    }

    // ------------------------------------------------ achievements
    // The game's list (names, texts, icons) from the installed game's title
    // data, and what the player unlocked from beside their saves
    // (achievements.h). Read again each time the page is opened.
    struct Achievements {
        bool stale = true;
        int last_frame = -10;
        fs::path source;                    // the image directory read
        std::vector<uint8_t> resource;      // its XDBF title data
        std::string resource_error;
        uint32_t locale = 0;                // asked for
        std::optional<sfr::TitleData> title;
        std::string error;
        ImTextureID atlas = 0;              // every icon, in a grid
        std::map<uint32_t, ImVec4> icons;   // image id -> uv min, uv max
        sfr::UnlockedAchievements unlocked;
        // How far the player is (achievement_progress.h), from their save.
        std::vector<sfr::AchievementProgress> progress;
    } achievements;

    // The achievements' texts follow the game's language (the disc has
    // English, Japanese, German, French, Spanish and Italian); "auto" and a
    // Chinese launcher read English.
    uint32_t achievement_locale() const {
        const uint32_t id = sfr::game_language_id(settings.game_language);
        return id ? id : 1;
    }
    void read_achievement_resource() {
        if (!achievements.resource.empty() && achievements.source == settings.image_directory) return;
        achievements.source = settings.image_directory;
        achievements.resource_error.clear();
        achievements.resource = sfr::is_image_directory(settings.image_directory)
            ? sfr::read_title_resource(settings.image_directory, &achievements.resource_error)
            : std::vector<uint8_t>{};
        achievements.title.reset();
    }
    // Before the fonts are built: Japanese names need their glyphs.
    void prepare_achievement_glyphs() {
        if (achievement_locale() != 2) return;
        read_achievement_resource();
        if (const auto title = sfr::parse_title_data(achievements.resource, 2); title && title->locale == 2)
            for (const auto& a : title->achievements) {
                font_extra_text.push_back(a.name);
                font_extra_text.push_back(a.description);
                font_extra_text.push_back(a.locked_description);
            }
    }
    bool font_draws(const std::string& text) const {
        if (!fonts.body) return false;
        for (const char* at = text.c_str(); *at;) {
            unsigned int codepoint = 0;
            at += ImTextCharFromUtf8(&codepoint, at, nullptr);
            if (codepoint >= 0x80 && codepoint != 0x3000 && !fonts.body->FindGlyphNoFallback(ImWchar(codepoint))) return false;
        }
        return true;
    }
    void refresh_achievements() {
        achievements.stale = false;
        const fs::path unlocked_file = sfr::newest_achievement_file(sfr::resolved_save_directory(settings, directory));
        achievements.unlocked = sfr::read_unlocked(unlocked_file);
        achievements.progress = unlocked_file.empty() ? std::vector<sfr::AchievementProgress>{}
                                                      : sfr::read_player_progress(unlocked_file.parent_path());
        const fs::path before = achievements.source;
        read_achievement_resource();
        if (achievements.title && achievements.source == before && achievements.locale == achievement_locale()) return;
        achievements.locale = achievement_locale();
        release_texture(achievements.atlas);
        achievements.atlas = 0;
        achievements.icons.clear();
        achievements.error = achievements.resource_error;
        achievements.title.reset();
        if (achievements.resource.empty()) return;
        achievements.title = sfr::parse_title_data(achievements.resource, achievements.locale, &achievements.error);
        // Texts the fonts cannot draw (Japanese read after the fonts were
        // built): English instead.
        if (achievements.title && achievements.title->locale != 1 &&
            !std::all_of(achievements.title->achievements.begin(), achievements.title->achievements.end(),
                         [&](const sfr::TitleAchievement& a) {
                             return font_draws(a.name) && font_draws(a.description) && font_draws(a.locked_description);
                         }))
            achievements.title = sfr::parse_title_data(achievements.resource, 1, &achievements.error);
        if (!achievements.title) return;
        // The icons, 64 x 64 each, in one texture eight wide.
        constexpr int cell = 64, columns = 8;
        const auto& images = achievements.title->images;
        if (images.empty()) return;
        const int rows = int((images.size() + columns - 1) / columns), width = cell * columns, height = cell * rows;
        std::vector<uint8_t> atlas(size_t(width) * height * 4, 0);
        int slot = 0;
        for (const auto& [id, png] : images) {
            const sfr::DecodedImage picture = sfr::decode_png(png);
            if (!picture) continue;
            const int x0 = slot % columns * cell, y0 = slot / columns * cell;
            for (int y = 0; y < cell; ++y)
                for (int x = 0; x < cell; ++x) {
                    const uint32_t sx = uint32_t(x) * picture.width / cell, sy = uint32_t(y) * picture.height / cell;
                    std::memcpy(&atlas[(size_t(y0 + y) * width + x0 + x) * 4], &picture.rgba[(size_t(sy) * picture.width + sx) * 4], 4);
                }
            achievements.icons[id] = ImVec4(float(x0) / width, float(y0) / height, float(x0 + cell) / width, float(y0 + cell) / height);
            ++slot;
        }
        achievements.atlas = make_texture(atlas.data(), width, height);
        if (!achievements.atlas) achievements.icons.clear();
    }

    static std::string local_time_text(int64_t seconds) {
        const std::time_t time = std::time_t(seconds);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &time);
#else
        localtime_r(&time, &local);
#endif
        char text[32];
        std::strftime(text, sizeof text, "%Y-%m-%d %H:%M", &local);
        return text;
    }

    // One achievement: its icon, name, gamerscore, text and when it was
    // unlocked. A row the pad and keyboard step through (and so scroll).
    void achievement_row(const sfr::TitleAchievement& a, const sfr::UnlockedAchievement* unlocked) {
        ImGui::PushID(int(a.id));
        const bool hidden = !unlocked && a.secret();
        const float icon = 64 * scale, gap = 16 * scale, width = content_width;
        char score[16];
        std::snprintf(score, sizeof score, "%u G", unsigned(a.gamerscore));
        ImFont* heading = fonts.heading ? fonts.heading : ImGui::GetFont();
        ImFont* body = ImGui::GetFont();
        const float score_width = heading->CalcTextSizeA(heading->FontSize, FLT_MAX, 0.0f, score).x;
        const float text_width = (std::max)(width - icon - gap - score_width - gap, 40 * scale);
        const std::string name = hidden ? tr(AchievementSecret) : a.name;
        const std::string text = wrapped(hidden ? tr(AchievementSecretHint) : unlocked ? a.description.c_str() : a.locked_description.c_str(), text_width);
        char status[96];
        // A locked one that needs a number of things says how far the player is.
        const sfr::AchievementProgress* progress = unlocked ? nullptr : sfr::find_progress(achievements.progress, a.id);
        if (unlocked) std::snprintf(status, sizeof status, tr(AchievementUnlocked), local_time_text(unlocked->unlocked).c_str());
        else if (progress) std::snprintf(status, sizeof status, tr(AchievementProgressText), unsigned(progress->value), unsigned(progress->target));
        else std::snprintf(status, sizeof status, "%s", tr(AchievementLocked));
        const float line = ImGui::GetTextLineHeight();
        const float text_height = heading->FontSize + 4 * scale + body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, text.c_str()).y + 4 * scale + line;
        const float height = (std::max)(icon, text_height);

        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##achievement", ImVec2(width, height), ImGuiButtonFlags_EnableNav);
        const float lit = focus_amount(ImGui::IsItemFocused() && nav_visible());
        ImDrawList* draw = ImGui::GetWindowDrawList();
        if (lit > 0.01f) {
            const float pad = 10 * scale;
            const ImVec2 a0(at.x - pad, at.y - pad * 0.6f), b0(at.x + width + pad, at.y + height + pad * 0.6f);
            draw->AddRectFilledMultiColor(a0, b0, color(accent, 0.30f * lit), color(accent, 0.06f * lit),
                                          color(accent, 0.06f * lit), color(accent, 0.30f * lit));
            draw->AddRectFilled(a0, ImVec2(a0.x + 4 * scale, b0.y), color(cyan, lit), 2 * scale);
        }
        const ImVec2 icon_min(at.x, at.y + (height - icon) * 0.5f), icon_max(icon_min.x + icon, icon_min.y + icon);
        const auto uv = achievements.icons.find(a.image_id);
        if (!hidden && achievements.atlas && uv != achievements.icons.end()) {
            draw->AddImageRounded(achievements.atlas, icon_min, icon_max, ImVec2(uv->second.x, uv->second.y),
                                  ImVec2(uv->second.z, uv->second.w), unlocked ? IM_COL32_WHITE : IM_COL32(120, 120, 130, 150),
                                  6 * scale);
        } else {
            draw->AddRectFilled(icon_min, icon_max, IM_COL32(255, 255, 255, 18), 6 * scale);
            const ImVec2 mark = heading->CalcTextSizeA(heading->FontSize, FLT_MAX, 0.0f, "?");
            draw->AddText(heading, heading->FontSize, ImVec2(icon_min.x + (icon - mark.x) * 0.5f, icon_min.y + (icon - mark.y) * 0.5f),
                          color(dim_text, 0.8f), "?");
        }
        if (unlocked)
            draw->AddRect(icon_min, icon_max, color(cyan, 0.9f), 6 * scale, 0, 2 * scale);
        const float x = at.x + icon + gap;
        float y = at.y + (height - text_height) * 0.5f;
        draw->AddText(heading, heading->FontSize, ImVec2(x, y), unlocked ? IM_COL32_WHITE : color(dim_text, 1.0f), name.c_str());
        draw->AddText(heading, heading->FontSize, ImVec2(at.x + width - score_width, y),
                      unlocked ? color(cyan, 1.0f) : color(dim_text, 0.8f), score);
        y += heading->FontSize + 4 * scale;
        draw->AddText(body, body->FontSize, ImVec2(x, y), color(dim_text, unlocked ? 1.0f : 0.8f), text.c_str());
        y += body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, text.c_str()).y + 4 * scale;
        draw->AddText(body, body->FontSize, ImVec2(x, y), unlocked ? color(cyan, 1.0f) : color(dim_text, progress ? 0.9f : 0.6f), status);
        if (progress && progress->target) {
            // And a bar filling with it, after the text.
            const float status_width = body->CalcTextSizeA(body->FontSize, FLT_MAX, 0.0f, status).x;
            const float bar_x = x + status_width + 12 * scale, bar_w = (std::min)(160 * scale, at.x + width - bar_x);
            const float bar_h = 6 * scale, bar_y = y + (line - bar_h) * 0.5f;
            if (bar_w > 20 * scale) {
                draw->AddRectFilled(ImVec2(bar_x, bar_y), ImVec2(bar_x + bar_w, bar_y + bar_h), IM_COL32(255, 255, 255, 24), bar_h * 0.5f);
                const float fill = float(progress->value) / float(progress->target);
                if (fill > 0)
                    draw->AddRectFilled(ImVec2(bar_x, bar_y), ImVec2(bar_x + (std::max)(bar_h, bar_w * fill), bar_y + bar_h),
                                        color(cyan, 0.9f), bar_h * 0.5f);
            }
        }
        ImGui::Dummy(ImVec2(0, 10 * scale));
        ImGui::PopID();
    }

    void achievements_settings() {
        if (achievements.stale || ImGui::GetFrameCount() - achievements.last_frame > 1) refresh_achievements();
        achievements.last_frame = ImGui::GetFrameCount();
        // The in-game notification (Issue #288): the page opens on its
        // switch, and Down steps into the list.
        setting_row(tr(AchievementToasts), tr(AchievementToastsHint), ImGui::GetFrameHeight() * 1.9f, scale,
                    [&] { toggle("##achievement_toasts", &settings.achievement_notifications); });
        const auto hint = [this] {
            ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
            ImGui::TextUnformatted(wrapped(tr(AchievementsHint), room()).c_str());
            ImGui::PopStyleColor();
        };
        if (!achievements.title) {
            hint();
            char text[512];
            if (!sfr::is_image_directory(settings.image_directory)) std::snprintf(text, sizeof text, "%s", tr(AchievementsNoGame));
            else std::snprintf(text, sizeof text, tr(AchievementsUnreadable), achievements.error.c_str());
            ImGui::Dummy(ImVec2(0, 8 * scale));
            ImGui::TextColored(warning_text, "%s", wrapped(text, room()).c_str());
            return;
        }
        const auto& list = achievements.title->achievements;
        int unlocked = 0, score = 0, total_score = 0;
        for (const auto& a : list) {
            total_score += a.gamerscore;
            if (achievements.unlocked.find(a.id)) {
                ++unlocked;
                score += a.gamerscore;
            }
        }
        // The totals, and a bar filling with them.
        ImGui::Dummy(ImVec2(0, 6 * scale));
        char summary[96], points[64];
        std::snprintf(summary, sizeof summary, tr(AchievementsSummary), unlocked, int(list.size()));
        std::snprintf(points, sizeof points, tr(AchievementsScore), score, total_score);
        ImGui::PushFont(fonts.heading);
        ImGui::TextUnformatted(summary);
        ImGui::SameLine(content_width - ImGui::CalcTextSize(points).x);
        ImGui::TextColored(cyan, "%s", points);
        ImGui::PopFont();
        {
            const ImVec2 at = ImGui::GetCursorScreenPos();
            const float bar = 8 * scale, fill = list.empty() ? 0.0f : float(unlocked) / float(list.size());
            ImDrawList* draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(at, ImVec2(at.x + content_width, at.y + bar), IM_COL32(255, 255, 255, 24), bar * 0.5f);
            if (fill > 0)
                draw->AddRectFilledMultiColor(at, ImVec2(at.x + content_width * fill, at.y + bar), color(accent, 1.0f),
                                              color(cyan, 1.0f), color(cyan, 1.0f), color(accent, 1.0f));
            ImGui::Dummy(ImVec2(content_width, bar + 4 * scale));
        }
        if (!achievements.unlocked.player.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
            ImGui::Text(tr(AchievementsPlayer), achievements.unlocked.player.c_str());
            ImGui::PopStyleColor();
        }
        hint();
        // Unlocked ones first, the newest at the top; then the rest in the
        // game's order.
        std::vector<std::pair<const sfr::TitleAchievement*, const sfr::UnlockedAchievement*>> rows;
        for (const auto& a : list) rows.emplace_back(&a, achievements.unlocked.find(a.id));
        std::stable_sort(rows.begin(), rows.end(), [](const auto& l, const auto& r) {
            if (bool(l.second) != bool(r.second)) return bool(l.second);
            return l.second && r.second && l.second->unlocked > r.second->unlocked;
        });
        bool locked_heading = false;
        if (unlocked) settings_section(SectionUnlocked);
        for (const auto& [a, when] : rows) {
            if (!when && !locked_heading) {
                settings_section(SectionLocked);
                locked_heading = true;
            }
            achievement_row(*a, when);
        }
    }

    // The Avatar page: the models added (settings.avatar_models), one of them
    // chosen or none (Issue #132). Android keeps its own copy of each.
    void avatar_model_settings() {
        ImGui::PushID("avatar_model");
        ImGui::PushFont(fonts.heading);
        ImGui::TextUnformatted(tr(AvatarModel));
        ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
        ImGui::TextWrapped("%s", wrapped(tr(AvatarModelHint), room()).c_str());
        ImGui::PopStyleColor();
        if (focus_first_control) {
            focus_next();
            focus_first_control = false;
        }
        const auto add = [&](const fs::path& model) {
            auto& models = settings.avatar_models;
            if (std::find(models.begin(), models.end(), model) == models.end()) {
                if (models.size() >= sfr::LauncherSettings::max_avatar_models) return;
                models.push_back(model);
            }
            settings.avatar_model = model;
        };
        if (ImGui::RadioButton(tr(AvatarNoModel), settings.avatar_model.empty())) {
            settings.avatar_model.clear();
            ::play(sfr::UiSound::confirm);
        }
        std::optional<size_t> removed;
        std::error_code error;
        // The body choices line up after the longest name, or go under the
        // names when that would push them and Remove off the panel (a long
        // file name, a narrow window): there is no sideways scrolling here.
        float names = 0;
        for (const auto& model : settings.avatar_models)
            names = (std::max)(names, ImGui::CalcTextSize((utf8(model.filename()) + "  (?)").c_str()).x);
        const ImGuiStyle& style = ImGui::GetStyle();
        const float radio = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x;
        const float row_start = ImGui::GetCursorPosX();
        const float controls = 2 * radio + ImGui::CalcTextSize(tr(AvatarMale)).x + ImGui::CalcTextSize(tr(AvatarFemale)).x +
                               ImGui::CalcTextSize(tr(AvatarRemove)).x + 3 * style.ItemSpacing.x + 40 * scale;
        const float beside = row_start + radio + names + 16 * scale;
        const bool body_beside = beside + controls <= row_start + ImGui::GetContentRegionAvail().x;
        for (size_t i = 0; i < settings.avatar_models.size(); ++i) {
            const auto& model = settings.avatar_models[i];
            ImGui::PushID(int(i));
            const fs::path shown = model.is_absolute() ? model : (directory / model).lexically_normal();
            const bool missing = !fs::is_regular_file(shown, error);
            std::string name = utf8(model.filename());
            if (missing) name += "  (?)";
            if (ImGui::RadioButton(name.c_str(), settings.avatar_model == model)) {
                settings.avatar_model = model;
                avatar_model_import_failed = false;
                ::play(sfr::UiSound::confirm);
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", utf8(shown).c_str());
            // Issue #324: the body the game uses with this model.
            for (const bool body_female : {false, true}) {
                const bool is_female = sfr::avatar_model_female(settings, model);
                if (body_female) ImGui::SameLine();
                else if (body_beside) ImGui::SameLine(beside);
                else ImGui::SetCursorPosX(row_start + radio);
                if (ImGui::RadioButton(tr(body_female ? AvatarFemale : AvatarMale), is_female == body_female) &&
                    is_female != body_female) {
                    if (body_female) settings.avatar_female_models.push_back(model);
                    else std::erase(settings.avatar_female_models, model);
                    ::play(sfr::UiSound::confirm);
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", wrapped(tr(AvatarBodyHint), 420 * scale).c_str());
            }
            ImGui::SameLine();
            if (small_button(tr(AvatarRemove), scale)) removed = i;
            ImGui::PopID();
        }
        if (removed) {
            const fs::path model = settings.avatar_models[*removed];
            settings.avatar_models.erase(settings.avatar_models.begin() + std::ptrdiff_t(*removed));
            if (settings.avatar_model == model) settings.avatar_model.clear();
            std::erase(settings.avatar_female_models, model);
#ifdef __ANDROID__
            // The copy this launcher made of it.
            if (model.parent_path() == directory / "avatar-models" || model == directory / "avatar-model.vrm")
                fs::remove(model, error);
#endif
        }
        if (small_button(tr(AvatarAdd), scale)) {
            const auto start = settings.avatar_model.empty() ? directory : sfr::resolved_avatar_model(settings, directory);
            if (auto chosen = sfr::launcher::pick_path(start, false, sfr::launcher::FileFilter::AvatarModel)) {
#ifdef __ANDROID__
                // A document descriptor belongs to this launcher process.
                // Keep an app-local copy, one per model, that GameActivity
                // can reopen.
                const auto folder = directory / "avatar-models";
                fs::create_directories(folder, error);
                fs::path name = fs::path(sfr::launcher::source_name(*chosen)).filename();
                if (name.empty() || name.extension().empty()) name = "avatar.vrm";
                fs::path model = folder / name;
                for (int n = 2; fs::exists(model, error); ++n)
                    model = folder / (name.stem().string() + "-" + std::to_string(n) + name.extension().string());
                avatar_model_import_failed = !sfr::launcher::copy_picked_file(*chosen, model);
                if (!avatar_model_import_failed) add(model);
#else
                add(*chosen);
#endif
            }
        }
#ifndef __ANDROID__
        // Also allow a typed path on desktops without a native picker.
        static char typed[4096]{};
        ImGui::SetNextItemWidth(content_width);
        if (ImGui::InputTextWithHint("##model_path", tr(AvatarTypePath), typed, sizeof typed,
                                     ImGuiInputTextFlags_EnterReturnsTrue) && typed[0]) {
            add(fs::path(std::u8string(typed, typed + std::strlen(typed))));
            typed[0] = 0;
        }
#endif
        const bool missing = !settings.avatar_model.empty() && !fs::is_regular_file(sfr::resolved_avatar_model(settings, directory), error);
        if (missing || avatar_model_import_failed) {
            ImGui::PushStyleColor(ImGuiCol_Text, warning_text);
            ImGui::TextWrapped("%s", wrapped(tr(avatar_model_import_failed ? AvatarModelImportFailed : AvatarModelMissing), room()).c_str());
            ImGui::PopStyleColor();
        }
        ImGui::Dummy(ImVec2(0, 10 * scale));
        ImGui::PopID();
    }

    // A Kinect v2's depth view, and Recompiled's tuning when that is chosen.
    void kinect_v2_view_rows(float width, float scale) {
        // Recompiled first (the default), then Simulated, then Original.
        static constexpr const char* values[] = {"ideal", "fit", "sensor"};
        static constexpr Text labels[] = {V2ViewIdeal, V2ViewFit, V2ViewSensor};
        static constexpr Text hints[] = {V2ViewHintIdeal, V2ViewHintFit, V2ViewHintSensor};
        int chosen = 0;
        for (int i = 0; i < 3; ++i) if (settings.kinect_v2_view == values[i]) chosen = i;
        const int described = v2_view_hovered >= 0 ? v2_view_hovered : chosen;
        setting_row(tr(V2View), tr(hints[described]), width, scale, [&] {
            v2_view_hovered = -1;
            ImGui::SetNextItemWidth(width);
            if (ImGui::BeginCombo("##v2_view", tr(labels[chosen]))) {
                for (int i = 0; i < 3; ++i) {
                    if (ImGui::Selectable(tr(labels[i]), chosen == i)) settings.kinect_v2_view = values[i];
                    if (ImGui::IsItemHovered() || ImGui::IsItemFocused()) v2_view_hovered = i;
                }
                ImGui::EndCombo();
            }
        });
    }

    // Recompiled's fine tuning, one slider a row (in the Advanced settings).
    void kinect_v2_tuning_rows(float width, float scale) {
        // One slider a row, in whole units, as wide as the camera row.
        const auto slider = [&](Text label, Text hint, const char* id, uint32_t& value, int low, int high, int step,
                                const std::function<void(char*, size_t, int)>& show) {
            setting_row(tr(label), tr(hint), width, scale, [&] {
                int shown_value = int(value);
                char shown[48];
                show(shown, sizeof shown, shown_value);
                ImGui::SetNextItemWidth(width);
                bool moved = ImGui::SliderInt(id, &shown_value, low, high, shown);
                moved |= slider_steps(&shown_value, low, high, step);
                if (moved) value = uint32_t(std::clamp(shown_value, low, high));
            });
        };
        const auto centimetres = [](char* out, size_t size, int value) { std::snprintf(out, size, "%.2f m", value / 100.0); };
        slider(V2Distance, V2DistanceHint, "##v2_distance", settings.kinect_v2_distance, 100, 400, 5, centimetres);
        slider(V2Height, V2HeightHint, "##v2_height", settings.kinect_v2_height, 20, 200, 5, centimetres);
        slider(V2Follow, V2FollowHint, "##v2_follow", settings.kinect_v2_follow, 2, 200, 1,
               [](char* out, size_t size, int value) { std::snprintf(out, size, "%.1f s", value / 10.0); });
        slider(V2Deadband, V2DeadbandHint, "##v2_deadband", settings.kinect_v2_deadband, 0, 100, 1, centimetres);
    }

    void motion_settings() {
        const float switch_width = ImGui::GetFrameHeight() * 1.9f;
        const float camera_width = 150 * scale;
        // The hint says what the chosen setting does, or while the list is
        // open the one under the pointer (from the frame before).
        static constexpr const char* camera_values[] = {"off", "motion", "kinect", "kinect_v2"};
        static constexpr Text camera_hints[] = {CameraHintOff, CameraHint, CameraHintKinect, CameraHintKinectV2};
        // The picture-only choice is gone: an old setting means off.
        if (settings.camera == "picture") settings.camera = "off";
        int camera_chosen = 0;
        for (int i = 0; i < 4; ++i) if (settings.camera == camera_values[i]) camera_chosen = i;
        const int camera_described = camera_hovered >= 0 ? camera_hovered : camera_chosen;
        const bool kinect_v2_chosen = settings.camera == "kinect_v2";
        const bool kinect_chosen = settings.camera == "kinect" || kinect_v2_chosen;
        // What the sensor sees, in a window of its own: whether it works,
        // its cameras and skeletons, and its tilt. Its button sits in the
        // camera's row.
        if (kinect_chosen && kinect_preview) {
            if (const std::string why = kinect_preview->failure(); !why.empty()) kinect_failure = why;
            if (kinect_preview->closed()) kinect_preview.reset();
            // The view and Recompiled's tuning as they are now, so the open
            // preview follows the sliders; the preview never writes back.
            else kinect_preview->set_depth_choice(sfr::launcher_kinect_depth_choice(settings));
        }
        const float preview_button = (std::max)(ImGui::CalcTextSize(tr(KinectPreviewOpen)).x,
                                                ImGui::CalcTextSize(tr(KinectPreviewClose)).x) + ImGui::GetStyle().FramePadding.x * 4;
        // The Kinect's preview window is Windows' only (kinect_preview_window.cpp).
#ifdef _WIN32
        constexpr bool kinect_preview_available = true;
#else
        constexpr bool kinect_preview_available = false;
#endif
        // A webcam's picture window sits in the same place (Windows only).
        bool webcam_preview = false;
#ifdef _WIN32
        webcam_preview = settings.camera == "motion";
#endif
        // Which camera: the host's list, read once and again whenever the
        // camera is turned on, since one may have been plugged in since.
        // A Kinect is the host's only one: no list, only whether it answers.
        if (settings.camera == "motion" && cameras_listed_for != settings.camera) {
            cameras = sfr::CameraCapture::devices();
            cameras_listed_for = settings.camera;
        }
        if (camera_preview && camera_preview->closed()) camera_preview.reset();
        // The camera is remembered by name, so the row shows the saved
        // name even when that camera is not here today.
        const char* current = settings.camera_device.empty()
                                  ? (cameras.empty() ? tr(CameraNone) : cameras.front().c_str())
                                  : settings.camera_device.c_str();
        const float row_width = (kinect_chosen && kinect_preview_available) || webcam_preview
                                    ? camera_width + ImGui::GetStyle().ItemSpacing.x + preview_button
                                    : camera_width;
        setting_row(tr(CameraLabel), tr(camera_hints[camera_described]), row_width, scale, [&] {
            const Text labels[] = {CameraOff, CameraMotion, CameraKinect, CameraKinectV2};
            // A real sensor only where there is a runtime to reach it (a Mac
            // reaches both kinds through libfreenect and libfreenect2, #305).
            const int choices = sfr::KinectSensor::supported() ? 4 : 2;
            const int chosen = (std::min)(camera_chosen, choices - 1);
            camera_hovered = -1;
            const float control_x = ImGui::GetCursorPosX();
            ImGui::SetNextItemWidth(camera_width);
            if (ImGui::BeginCombo("##camera", tr(labels[chosen]))) {
                for (int i = 0; i < choices; ++i) {
                    if (ImGui::Selectable(tr(labels[i]), chosen == i)) settings.camera = camera_values[i];
                    if (ImGui::IsItemHovered() || ImGui::IsItemFocused()) camera_hovered = i;
                }
                ImGui::EndCombo();
            }
            if (kinect_chosen && kinect_preview_available) {
                ImGui::SameLine();
                if (ImGui::Button(tr(kinect_preview ? KinectPreviewClose : KinectPreviewOpen), ImVec2(preview_button, 0))) {
                    if (kinect_preview) kinect_preview.reset();
                    else {
                        kinect_failure.clear();
                        kinect_preview = sfr::KinectPreviewWindow::open(language == 1, kinect_v2_chosen ? 2 : 1,
                                                                        sfr::launcher_kinect_depth_choice(settings));
                    }
                }
            } else if (webcam_preview) {
                ImGui::SameLine();
                ImGui::BeginDisabled(cameras.empty());
                if (ImGui::Button(tr(camera_preview ? KinectPreviewClose : KinectPreviewOpen), ImVec2(preview_button, 0))) {
                    if (camera_preview) camera_preview.reset();
                    else camera_preview = sfr::CameraPreviewWindow::open(current, language == 1);
                }
                ImGui::EndDisabled();
            }
            // A webcam's list sits under the row's controls, beside the hint,
            // as wide as the row; the hint is drawn after this from the same
            // line, on the left.
            if (settings.camera == "motion") {
                const float line_x = ImGui::GetCursorPosX(), line_y = ImGui::GetCursorPosY();
                ImGui::SetCursorPos(ImVec2(control_x, line_y));
                ImGui::SetNextItemWidth(row_width);
                if (ImGui::BeginCombo("##camera_device", current)) {
                    for (const auto& camera : cameras)
                        if (ImGui::Selectable(camera.c_str(), camera == settings.camera_device)) {
                            settings.camera_device = camera;
                            camera_trial.store(CameraTrial::none);
                        }
                    ImGui::EndCombo();
                }
                ImGui::SetCursorPos(ImVec2(line_x, line_y));
            }
        });
        // The Kinect's own indicators mean nothing without a camera (Issue
        // #274); with one they always show.
        if (settings.camera == "off")
            setting_row(tr(HideKinectUi), tr(HideKinectUiHint), switch_width, scale,
                        [&] { toggle("##hide_kinect_ui", &settings.hide_kinect_ui); });
        if (kinect_chosen) {
            // Anything short of a working sensor: what to install and check.
            if (!kinect_failure.empty()) {
                const Text why = kinect_failure == "no-runtime" || kinect_failure == "incomplete-runtime" ? KinectNoRuntime
                                 : kinect_failure == "no-sensor"                                           ? KinectNoSensor
                                                                                                           : KinectFailed;
                const float padding = ImGui::GetStyle().FramePadding.x * 4;
                // The Xbox 360 choice falls back to a v2, so it offers both;
                // the v2 choice never opens a v1.
                const float v1_width = kinect_v2_chosen ? 0.0f : ImGui::CalcTextSize(tr(KinectDownload)).x + padding;
                const float v2_width = ImGui::CalcTextSize(tr(KinectDownloadV2)).x + padding;
                setting_row(tr(why), tr(KinectInstallHint),
                            v1_width + v2_width + (kinect_v2_chosen ? 0.0f : ImGui::GetStyle().ItemSpacing.x), scale, [&] {
                    if (!kinect_v2_chosen) {
                        if (ImGui::Button(tr(KinectDownload), ImVec2(v1_width, 0)))
                            sfr::launcher::open_url("https://www.microsoft.com/download/details.aspx?id=40278");
                        ImGui::SameLine();
                    }
                    if (ImGui::Button(tr(KinectDownloadV2), ImVec2(v2_width, 0)))
                        sfr::launcher::open_url("https://www.microsoft.com/download/details.aspx?id=44561");
                });
            }
            // No smoothing setting: the game smooths a real Kinect's
            // skeletons itself, once, as the title asks (nui_smooth_hooks.cpp).
            if (kinect_v2_chosen) kinect_v2_view_rows(row_width, scale);
        } else if (settings.camera != "off") {
            if (settings.camera == "motion") {
                setting_row(tr(CameraMirror), tr(CameraMirrorHint), switch_width, scale,
                            [&] { toggle("##camera_mirror", &settings.camera_mirror); });
#ifdef _WIN32
                setting_row(tr(CameraDebug), tr(CameraDebugHint), switch_width, scale,
                            [&] { toggle("##camera_debug", &settings.camera_debug); });
#endif
            }
        }
        if (settings.camera == "motion" || settings.camera == "kinect" || kinect_v2_chosen) {
            // Fine tuning, folded away until asked for: Recompiled's and the
            // menu cursor's. With a Kinect the sliders are as wide as the
            // camera row above them.
            collapsible_section(V2Advanced, advanced_open);
            if (advanced_open) {
                if (kinect_v2_chosen && settings.kinect_v2_view == "ideal") kinect_v2_tuning_rows(row_width, scale);
                const float slider_width = kinect_chosen ? row_width : 220 * scale;
                setting_row(tr(MenuSteady), tr(MenuSteadyHint), slider_width, scale, [&] {
                    int radius = int((std::min)(menu_steady_for(settings), 30u));
                    char shown[32];
                    if (radius) std::snprintf(shown, sizeof shown, "%d mm", radius);
                    else std::snprintf(shown, sizeof shown, "%s", tr(MenuSteadyOff));
                    ImGui::SetNextItemWidth(slider_width);
                    bool moved = ImGui::SliderInt("##menu_steady", &radius, 0, 30, shown);
                    moved |= slider_steps(&radius, 0, 30, 1);
                    if (moved) menu_steady_for(settings) = uint32_t(std::clamp(radius, 0, 30));
                });
                setting_row(tr(BodyCursor), tr(BodyCursorHint), slider_width, scale,
                            [&] { cursor_smoothing_slider("##body_cursor", settings.body_cursor_smoothing, slider_width); });
                // For a bug report: numbers in game.log (motion_trace.h).
                setting_row(tr(MotionTrace), tr(MotionTraceHint), ImGui::GetFrameHeight() * 1.9f, scale,
                            [&] { toggle("##motion_trace", &settings.motion_trace); });
            }
        }
        if (sfr::VoiceRecognizer::supported()) {
            collapsible_section(SectionVoice, voice_open);
            if (voice_open)
                setting_row(tr(VoiceLabel), tr(VoiceHint), switch_width, scale, [&] { toggle("##voice", &settings.voice); });
        }
    }

    void performance_settings() {
        const float switch_width = ImGui::GetFrameHeight() * 1.9f;
        setting_row(tr(VertexCache), tr(VertexCacheHint), switch_width, scale, [&] { toggle("##vertex", &settings.vertex_cache); });
        setting_row(tr(GpuPipeline), tr(GpuPipelineHint), switch_width, scale, [&] { toggle("##pipeline", &settings.gpu_pipeline); });
#if !defined(__ANDROID__) && !defined(SFR_IOS)
        // Desktop games write their window's title (window_title.cpp on
        // Windows, NativePresentation::Impl::update_window_title elsewhere).
        setting_row(tr(TitleStats), tr(TitleStatsHint), switch_width, scale, [&] { toggle("##title_stats", &settings.title_stats); });
#endif
        // Drawn in the game itself, so every platform has it (Issue #236).
        setting_row(tr(FpsOverlay), tr(FpsOverlayHint), switch_width, scale, [&] { toggle("##fps_overlay", &settings.fps_overlay); });
        const float slider_width = 220 * scale;
        if (settings.fps_overlay) {
            setting_row(tr(FpsInset), tr(FpsInsetHint), slider_width, scale, [&] {
                int inset = int(settings.fps_inset);
                ImGui::SetNextItemWidth(slider_width);
                bool moved = ImGui::SliderInt("##fps_inset", &inset, 0, 20, "%d%%");
                moved |= slider_steps(&inset, 0, 20, 1);
                if (moved) settings.fps_inset = uint32_t(inset);
            });
        }
        // Frame skipping (race_frame_clock.h, SFR_RACE_FRAMESKIP).
        setting_row(tr(FrameskipLabel), tr(FrameskipHint), slider_width, scale, [&] {
            static constexpr std::pair<const char*, Text> modes[] = {
                {"auto", FrameskipAuto}, {"always", FrameskipAlways}, {"off", FrameskipOff}};
            const char* shown = tr(FrameskipAuto);
            for (const auto& [name, text] : modes)
                if (settings.race_frameskip == name) shown = tr(text);
            ImGui::SetNextItemWidth(slider_width);
            if (ImGui::BeginCombo("##race_frameskip", shown)) {
                for (const auto& [name, text] : modes) {
                    const bool chosen = settings.race_frameskip == name;
                    if (ImGui::Selectable(tr(text), chosen)) {
                        settings.race_frameskip = name;
                        ::play(sfr::UiSound::confirm);
                    }
                    if (chosen) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        });
        setting_row(tr(RaceEvery), tr(RaceEveryHint), slider_width, scale, [&] {
            int every = int(settings.race_render_every);
            ImGui::SetNextItemWidth(slider_width);
            bool moved = ImGui::SliderInt("##every", &every, 1, 4);
            moved |= slider_steps(&every, 1, 4, 1);
            if (moved) settings.race_render_every = uint32_t(every);
        });
    }

    // ------------------------------------------------ test options
    // Diagnosis switches (test_options.h), each at Default (nothing exported)
    // until a bug report asks for another choice. Only the ones that mean
    // something on this platform are shown.
    void test_settings() {
        ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
        ImGui::TextWrapped("%s", wrapped(tr(TestIntro), room()).c_str());
        ImGui::PopStyleColor();
        int changed = 0;
        for (const auto& option : sfr::test_options())
            if (sfr::test_option_applies(option) && settings.test_options.count(option.variable)) ++changed;
        ImGui::Dummy(ImVec2(0, 4 * scale));
        ImGui::AlignTextToFramePadding();
        if (changed) ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1), tr(TestActive), changed);
        else ImGui::TextColored(dim_text, "%s", tr(TestActiveNone));
        if (small_button(tr(TestReset), scale)) {
            settings.test_options.clear();
            ::play(sfr::UiSound::confirm);
        }
        const float combo_width = 220 * scale;
        int group = -1;
        for (const auto& option : sfr::test_options()) {
            if (!sfr::test_option_applies(option)) continue;
            if (int(option.group) != group) {
                group = int(option.group);
                ImGui::Dummy(ImVec2(0, 4 * scale));
                ImGui::PushStyleColor(ImGuiCol_Text, cyan);
                ImGui::SeparatorText(sfr::test_group_names[group][language]);
                ImGui::PopStyleColor();
                ImGui::Dummy(ImVec2(0, 4 * scale));
            }
            // The variable and the issue, so a request in an issue can name
            // either and the player finds the row.
            std::string hint = option.hint[language];
            hint += "  (";
            hint += option.variable;
            if (*option.issue) hint += std::string(", Issue ") + option.issue;
            hint += ')';
            setting_row(option.label[language], hint.c_str(), combo_width, scale, [&] {
                const auto chosen = settings.test_options.find(option.variable);
                const sfr::TestChoice* current =
                    chosen == settings.test_options.end() ? nullptr : sfr::find_test_choice(option, chosen->second);
                ImGui::SetNextItemWidth(combo_width);
                // A choice away from Default stands out.
                if (current) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.35f, 1));
                const bool open = ImGui::BeginCombo((std::string("##") + option.variable).c_str(),
                                                    current ? current->label[language] : tr(TestDefault));
                if (current) ImGui::PopStyleColor();
                if (open) {
                    if (ImGui::Selectable(tr(TestDefault), !current)) {
                        settings.test_options.erase(option.variable);
                        ::play(sfr::UiSound::confirm);
                    }
                    if (!current) ImGui::SetItemDefaultFocus();
                    for (const auto& choice : option.choices) {
                        const bool selected = current == &choice;
                        if (ImGui::Selectable(choice.label[language], selected)) {
                            settings.test_options[option.variable] = choice.value;
                            ::play(sfr::UiSound::confirm);
                        }
                        if (selected) ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
            });
        }
    }

    void reset_settings() {
        ImGui::Dummy(ImVec2(0, 6 * scale));
        if (small_button(tr(Defaults), scale)) {
            const auto image = settings.image_directory, assets = settings.asset_directory;
            const auto saves = settings.save_directory;  // the saves stay where they are
            const auto checked_at = settings.update_checked_at;  // the last update check's answer is not a setting
            const auto update_version = settings.update_version, update_url = settings.update_url;
            settings = {};
            settings.save_directory = saves;
            settings.update_checked_at = checked_at;
            settings.update_version = update_version;
            settings.update_url = update_url;
            avatar_model_import_failed = false;
            settings.image_directory = image;
            settings.asset_directory = assets;
            sfr::apply_default_window_size(settings, desktop_width, desktop_height);
            ui_sounds.enabled = settings.ui_sounds;
            apply_language(settings.language);
#if defined(__linux__) && !defined(__ANDROID__)
            sync_application_menu();  // on again by default
#endif
            bindings_read = false;  // the Controls page reads them again
            capturing = -1;
        }
    }

    void directory_row(const char* label, const char* hint, fs::path& path, bool ready) {
        ImGui::PushID(label);
        ImGui::PushFont(fonts.heading);
        ImGui::TextUnformatted(label);
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, ready ? ImVec4(0.45f, 0.90f, 0.55f, 1) : warning_text);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s  %s", ready ? "\xE2\x97\x8F" : "\xE2\x97\x8B", tr(ready ? Found : Missing));
        ImGui::PopStyleColor();
        ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
        ImGui::TextUnformatted(hint);
        ImGui::PopStyleColor();
        // Only the status where paths cannot be browsed (Android: the
        // installer's folders, which the player has no reason to change).
        if (!sfr::launcher::can_pick_folders()) {
            ImGui::Dummy(ImVec2(0, 6 * scale));
            ImGui::PopID();
            return;
        }
        const float browse_width = ImGui::CalcTextSize(tr(Browse)).x + ImGui::GetStyle().FramePadding.x * 2;
        std::string text = utf8(path);
        ImGui::SetNextItemWidth(content_width - browse_width - ImGui::GetStyle().ItemSpacing.x);
        char buffer[1024]{};
        text.copy(buffer, sizeof buffer - 1);
        if (ImGui::InputText("##path", buffer, sizeof buffer))
            path = fs::path(std::u8string(buffer, buffer + std::strlen(buffer)));
        focus_glow(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetStyle().FrameRounding,
                   focus_amount(ImGui::IsItemFocused() && nav_visible()), scale);
        ImGui::SameLine();
        if (focus_first_control) {
            focus_next();
            focus_first_control = false;
        }
        if (sfr::launcher::can_pick_folders() && small_button(tr(Browse), scale))
            if (auto chosen = sfr::launcher::pick_path(path, true)) path = *chosen;
        ImGui::Dummy(ImVec2(0, 10 * scale));
        ImGui::PopID();
    }

    // The saves' folder: empty is save/ beside the launcher, which the
    // field shows greyed. Whether it holds a save is looked up again only
    // when the folder changes, or every two seconds (the game may make one).
    fs::path save_checked_for;
    std::chrono::steady_clock::time_point save_checked_at{};
    bool save_present = false;

    void save_directory_row() {
        ImGui::Dummy(ImVec2(0, 10 * scale));
        ImGui::PushID("save_directory");
        const fs::path saves = sfr::resolved_save_directory(settings, directory);
        const auto now = std::chrono::steady_clock::now();
        if (saves != save_checked_for || now - save_checked_at > std::chrono::seconds(2)) {
            save_checked_for = saves;
            save_checked_at = now;
            save_present = sfr::has_game_save(saves);
        }
        ImGui::PushFont(fonts.heading);
        ImGui::TextUnformatted(tr(SaveDirectory));
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, save_present ? ImVec4(0.45f, 0.90f, 0.55f, 1) : dim_text);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s  %s", save_present ? "\xE2\x97\x8F" : "\xE2\x97\x8B", tr(save_present ? SaveFound : SaveNone));
        ImGui::PopStyleColor();
        ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
        ImGui::TextWrapped("%s", wrapped(tr(SaveDirectoryHint), room()).c_str());
        ImGui::PopStyleColor();
        const float browse_width = ImGui::CalcTextSize(tr(Browse)).x + ImGui::GetStyle().FramePadding.x * 2;
        ImGui::SetNextItemWidth(content_width - browse_width - ImGui::GetStyle().ItemSpacing.x);
        char buffer[1024]{};
        utf8(settings.save_directory).copy(buffer, sizeof buffer - 1);
        const std::string fallback = utf8(directory / "save");
        if (ImGui::InputTextWithHint("##path", fallback.c_str(), buffer, sizeof buffer))
            settings.save_directory = fs::path(std::u8string(buffer, buffer + std::strlen(buffer)));
        focus_glow(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetStyle().FrameRounding,
                   focus_amount(ImGui::IsItemFocused() && nav_visible()), scale);
        ImGui::SameLine();
        if (small_button(tr(Browse), scale))
            if (auto chosen = sfr::launcher::pick_path(saves, true)) settings.save_directory = *chosen;
        if (small_button(tr(SaveDefault), scale)) settings.save_directory.clear();
        ImGui::SameLine();
        if (small_button(tr(SaveOpen), scale)) {
            std::error_code error;
            fs::create_directories(saves, error);
            sfr::launcher::open_url(utf8(saves).c_str());
        }
        ImGui::Dummy(ImVec2(0, 10 * scale));
        ImGui::PopID();
    }

    void file_settings() {
#ifdef __ANDROID__
        settings_section(SectionDiagnostics);
        ImGui::TextWrapped("%s", wrapped(tr(ExportDiagnosticsHint), room()).c_str());
        if (small_button(tr(ExportDiagnostics), scale)) sfr::launcher::export_diagnostics();
        ImGui::Dummy(ImVec2(0, 12 * scale));
#endif
        directory_row(tr(ImageDirectory), tr(ImageDirectoryHint), settings.image_directory,
                      sfr::is_image_directory(settings.image_directory));
        directory_row(tr(AssetDirectory), tr(AssetDirectoryHint), settings.asset_directory,
                      sfr::is_asset_directory(settings.asset_directory));
        ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
        if (sfr::launcher::can_pick_folders()) ImGui::TextWrapped("%s", wrapped(tr(FilesHint), room()).c_str());
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 4 * scale));
        if (small_button(tr(sfr::launcher::can_pick_folders() ? InstallFromDisc : InstallFromImage), scale)) open_install_page();
        if (sfr::launcher::can_pick_folders()) save_directory_row();
        // Without the checkout's shader tools the game needs a pack.
        if (runtime_root.empty() && sfr::shader_tool_environment(directory).empty()) {
            ImGui::Dummy(ImVec2(0, 10 * scale));
            std::error_code error;
            const bool ready = fs::is_regular_file(directory / "shaders.pack", error);
            ImGui::PushFont(fonts.heading);
            ImGui::TextUnformatted(tr(ShaderPack));
            ImGui::PopFont();
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, ready ? ImVec4(0.45f, 0.90f, 0.55f, 1) : warning_text);
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s  %s", ready ? "\xE2\x97\x8F" : "\xE2\x97\x8B", tr(ready ? Found : Missing));
            ImGui::PopStyleColor();
            ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
            ImGui::TextWrapped("%s", wrapped(tr(ShaderPackHint), room()).c_str());
            ImGui::PopStyleColor();
            if (small_button(tr(ChoosePack), scale)) {
                if (auto chosen = sfr::launcher::pick_path(directory, false)) {
                    const bool copied = sfr::launcher::copy_picked_file(*chosen, directory / "shaders.pack");
                    // This pack is the player's: the marker tells the Android
                    // activity to leave it alone, instead of replacing it with
                    // the APK's own at the next update.
                    if (copied) std::ofstream(directory / "shaders.pack.bundled", std::ios::trunc) << "chosen";
                    ::play(copied ? sfr::UiSound::confirm : sfr::UiSound::error);
                }
            }
        }
    }

    void settings_page(ImVec2 size) {
        // A status or warning goes under the panel, which shrinks for it.
        const char* note = status ? status : !files_ready() ? tr(MissingFiles) : !shaders_available() ? tr(runtime_root.empty() && !sfr::launcher::can_pick_folders() ? NoShaderPack : NoShaderTools) : nullptr;
        const float top = content_top(), bottom = content_bottom(size) - (note ? 30 * scale : 0.0f);
        const float list_width = 220 * scale, x = margin * scale + slide();
        ImGui::SetCursorPos(ImVec2(x, top));
        tab_list(ImVec2(list_width, bottom - top));

        const ImVec2 panel_at(x + list_width + 16 * scale, top);
        const ImVec2 panel_size(size.x - margin * scale * 2 - list_width - 16 * scale, bottom - top);
        tab_fade = approach(tab_fade, 1.0f, 12.0f);
        {
            // The panel, drawn: translucent, rounded, a lit edge along its top.
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const ImVec2 min(panel_at.x, panel_at.y), max(panel_at.x + panel_size.x, panel_at.y + panel_size.y);
            draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_ChildBg), 14 * scale);
            draw->AddRect(min, max, ImGui::GetColorU32(ImGuiCol_Border), 14 * scale);
            draw->AddRectFilledMultiColor(ImVec2(min.x + 14 * scale, min.y), ImVec2(min.x + panel_size.x * 0.7f, min.y + 2 * scale),
                                          color(cyan, 0.8f), color(cyan, 0.0f), color(cyan, 0.0f), color(cyan, 0.8f));
        }
        const float pad_x = 30 * scale, pad_y = 24 * scale;
        // The rows scroll inside the panel: a tab with more of them than fit
        // used to draw straight through its rounded edge.
        const ImVec2 inside(panel_size.x - pad_x * 2, panel_size.y - pad_y * 2);
        ImGui::SetCursorPos(ImVec2(panel_at.x + pad_x + (1.0f - tab_fade) * 24 * scale, panel_at.y + pad_y));
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * tab_fade);
        const ImGuiWindowFlags panel_flags = ImGuiWindowFlags_NoBackground |
            (tab == ControlsTab ? ImGuiWindowFlags_AlwaysVerticalScrollbar : ImGuiWindowFlags_None);
        ImGui::PushID(tab); // Each category retains its own scroll and widget state.
        // Flattened: the pad and the keyboard move between the rows and the
        // buttons around them as one page. A plain child is a single item to
        // them, entered only with A, and lit by no control while focused.
        ImGui::BeginChild("settings", inside, ImGuiChildFlags_NavFlattened, panel_flags);
        // Account for the scrollbar before laying out the rows.
        content_width = ImGui::GetContentRegionAvail().x;
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + content_width);
        switch (tab) {
        case DisplayTab: display_settings(); break;
        case SoundTab: sound_settings(); break;
        case GeneralTab: general_settings(); break;
        case ControlsTab: controls_settings(); break;
        case MotionTab: motion_settings(); break;
        case AvatarTab: avatar_model_settings(); break;
        case ModsTab: mods_settings(); break;
        case AchievementsTab: achievements_settings(); break;
        case FilesTab: file_settings(); break;
        case TestTab: test_settings(); break;
        }
        ImGui::PopTextWrapPos();
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::PopStyleVar();

        if (note) {
            ImGui::SetCursorPos(ImVec2(margin * scale, bottom + 8 * scale));
            ImGui::PushTextWrapPos(size.x - margin * scale);
            ImGui::TextColored(status && !status_error ? dim_text : !shaders_available() && !status && files_ready()
                                   ? ImVec4(1.0f, 0.75f, 0.35f, 1) : warning_text, "%s", note);
            ImGui::PopTextWrapPos();
        }
        guide(size, {{Prompt::confirm, GuideSelect}, {Prompt::tabs, GuideTabs}, {Prompt::back, GuideQuit}, {Prompt::start, GuidePlay}});
        const bool typing = ImGui::GetIO().WantTextInput;
        const int step = question != Question::none || typing || capture_frame ? 0
            : ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_Q, false) || ImGui::IsKeyPressed(ImGuiKey_PageUp, false) ? -1
            : ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || ImGui::IsKeyPressed(ImGuiKey_E, false) || ImGui::IsKeyPressed(ImGuiKey_PageDown, false) ? 1 : 0;
        if (step) {
            select_tab((tab + step + TabCount) % TabCount);
        }
        const int pressed = actions(size, {{tr(Quit), false}, {tr(StartGame), true}}, 1);
        if (pressed == 0) quit_now = true;
        if (pressed == 1) play();
        if (!capture_frame && ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false) && question == Question::none) { ::play(sfr::UiSound::confirm); play(); }
    }

    void stopped_page(ImVec2 size) {
        page_heading(tr(Stopped), ImVec4(1.0f, 0.62f, 0.52f, 1));
        const float x = margin * scale + slide();
        ImGui::SetCursorPosX(x);
        ImGui::TextColored(dim_text, tr(StoppedDetail), exit_code);
#ifdef _WIN32
        // Vulkan or D3D12 that the driver could not start: Direct3D 11
        // (experimental) may run on the GPU (Issue #359). Never chosen for
        // the player: the game stays on what they picked.
        if (!settings.d3d11)
            for (const auto& line : stopped_lines)
                if (line.find("failed to create the Vulkan render") != std::string::npos ||
                    line.find("failed to create a Vulkan render") != std::string::npos ||
                    line.find("D3D12 render device") != std::string::npos ||
                    line.find("failed to create the D3D12 render") != std::string::npos ||
                    line.find("failed to create a D3D12 render") != std::string::npos) {
                    ImGui::SetCursorPosX(x);
                    ImGui::PushTextWrapPos(size.x - margin * scale);
                    ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1), "%s", tr(GraphicsFallback));
                    ImGui::PopTextWrapPos();
                    break;
                }
#endif
        // The runtime names why it stopped on a line of its own.
        for (const auto& line : stopped_lines)
            if (line.rfind("STOP ", 0) == 0) {
                ImGui::SetCursorPosX(x);
                ImGui::PushTextWrapPos(size.x - margin * scale);
                ImGui::TextWrapped("%s", line.c_str());
                ImGui::PopTextWrapPos();
            }
        ImGui::SetCursorPosX(x);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * scale, 14 * scale));
        ImGui::BeginChild("log", ImVec2(size.x - margin * scale * 2, content_bottom(size) - ImGui::GetCursorPosY()),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 3 * scale));
        ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
        for (const auto& line : stopped_lines) ImGui::TextUnformatted(line.c_str());
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        if (ImGui::IsWindowAppearing()) ImGui::SetScrollHereY(1.0f);
        ImGui::EndChild();
        ImGui::PopStyleVar();
        guide(size, {{Prompt::confirm, GuideSelect}, {Prompt::back, GuideBack}});
        const int pressed = sfr::launcher::can_open_log()
            ? actions(size, {{tr(OpenLog), false}, {tr(BackToSettings), true}}, 1)
            : actions(size, {{tr(BackToSettings), true}}, 0) + 1;
        if (pressed == 0 && sfr::launcher::can_open_log()) sfr::launcher::open_log(log_file);
        if (pressed == 1) { status = nullptr; set_page(Page::Settings); }
    }

    // ------------------------------------------------ install
    void open_install_page() {
        set_page(Page::Install);
        install_error.clear();
        install_cancelled = false;
    }

    void choose_source(bool folder) {
        const fs::path start = source.empty() ? directory : source;
        if (auto chosen = sfr::launcher::pick_path(start, folder)) use_source(*chosen);
    }

    void use_source(const fs::path& chosen) {
        source = chosen;
        summary = sfr::inspect_install_source(source);
        std::error_code error;
        fs::create_directories(game_directory(), error);
        available = free_bytes(error ? directory : game_directory());
        install_error.clear();
        install_cancelled = false;
        focus_start = true;
        ::play(source_installable() ? sfr::UiSound::confirm : sfr::UiSound::error);
    }

    bool source_installable() const {
        return summary.problem == sfr::SourceProblem::none && available >= sfr::install_space_needed(summary);
    }

    void start_install() {
        installation = std::make_unique<Installation>();
        Installation* running = installation.get();
        running->worker = std::thread([running, from = source, to = game_directory()] {
            try {
                sfr::install_game(from, to, [running](sfr::InstallStage stage, uint64_t done, uint64_t total,
                                                      const std::string& item) {
                    std::lock_guard hold(running->lock);
                    if (stage == sfr::InstallStage::copying && running->stage != stage)
                        running->copy_started = std::chrono::steady_clock::now();
                    running->stage = stage;
                    running->done = done;
                    running->total = total;
                    running->item = item;
                    return !running->cancel.load();
                });
            } catch (const sfr::InstallCancelled&) {
                std::lock_guard hold(running->lock);
                running->cancelled = true;
            } catch (const std::exception& e) {
                std::lock_guard hold(running->lock);
                running->error = e.what();
            }
            running->finished = true;
        });
        shown_progress = 0.0f;
        set_page(Page::Installing);
    }

    void finish_install() {
        installation->worker.join();
        const bool cancelled = installation->cancelled;
        const std::string error = installation->error;
        installation.reset();
        if (question == Question::cancel_install) question = Question::none;
        if (cancelled || !error.empty()) {
            set_page(Page::Install);
            install_cancelled = cancelled;
            install_error = error;
            ::play(cancelled ? sfr::UiSound::back : sfr::UiSound::error);
            return;
        }
        settings.image_directory = game_directory() / "image";
        settings.asset_directory = game_directory() / "assets";
        sfr::save_launcher_settings(settings_file, settings);
        set_page(Page::Installed);
        installed_at = ImGui::GetTime();
        ::play(sfr::UiSound::complete);
    }

    // Closing the launcher mid-install cancels it (the installer removes
    // its partial files).
    void abandon_install() {
        if (!installation) return;
        installation->cancel = true;
        installation->worker.join();
        installation.reset();
    }

    void install_page(ImVec2 size) {
#ifdef SFR_IOS
        // A disc image copied into the app's folder with the Files app is
        // taken as it is, without the document picker (Issue #185).
        if (source.empty() && ImGui::GetTime() - disc_search_at > 2.0) {
            disc_search_at = ImGui::GetTime();
            if (const auto found = sfr::launcher::find_disc_image(directory)) use_source(*found);
        }
        const Text intro = InstallIntroIos;
#else
        const Text intro = sfr::launcher::can_pick_folders() ? InstallIntro : InstallIntroFile;
#endif
        page_heading(tr(InstallTitle));
        const float x = margin * scale + slide();
        ImGui::SetCursorPosX(x);
        ImGui::PushTextWrapPos(size.x - margin * scale);
        ImGui::TextColored(dim_text, "%s", wrapped(tr(intro), room_to(size.x - margin * scale)).c_str());
        ImGui::PopTextWrapPos();
        ImGui::Dummy(ImVec2(0, 6 * scale));
        ImGui::SetCursorPosX(x);
        const float pick_width = 260 * scale, pick_height = 46 * scale;
        if (source.empty() && focus_start && ImGui::GetFrameCount() > 2) {
            focus_next();
            focus_start = false;
        }
        if (big_button(tr(ChooseIso), ImVec2(pick_width, pick_height), false, scale)) choose_source(false);
        if (sfr::launcher::can_pick_folders()) {
            ImGui::SameLine(0, 16 * scale);
            if (big_button(tr(ChooseFolder), ImVec2(pick_width, pick_height), false, scale)) choose_source(true);
        }

        if (!source.empty()) {
            ImGui::Dummy(ImVec2(0, 8 * scale));
            ImGui::SetCursorPosX(x);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24 * scale, 16 * scale));
            ImGui::BeginChild("source", ImVec2(size.x - margin * scale * 2, 0),
                              ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
            const bool ok = summary.problem == sfr::SourceProblem::none;
            {
                const ImVec2 at = ImGui::GetWindowPos();
                const float h = ImGui::GetWindowSize().y;
                ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(at.x, at.y + 12 * scale), ImVec2(at.x + 4 * scale, at.y + h - 12 * scale),
                                                          color(ok ? ImVec4(0.45f, 0.90f, 0.55f, 1) : warning_text, 1.0f), 2 * scale);
            }
            ImGui::PushFont(fonts.heading);
            ImGui::TextUnformatted(tr(summary.kind == sfr::SourceKind::folder ? SourceFolder : SourceDisc));
            ImGui::PopFont();
            ImGui::PushStyleColor(ImGuiCol_Text, dim_text);
            ImGui::TextWrapped("%s", sfr::launcher::source_name(source).c_str());
            ImGui::PopStyleColor();
            const Text verdict = ok ? SourceReady
                : summary.problem == sfr::SourceProblem::wrong_game ? SourceWrongGame
                : summary.problem == sfr::SourceProblem::not_a_disc ? SourceNotADisc : SourceUnreadable;
            ImGui::TextColored(ok ? ImVec4(0.45f, 0.90f, 0.55f, 1) : warning_text, "%s  %s",
                               ok ? "\xE2\x97\x8F" : "\xE2\x97\x8B", tr(verdict));
            // Why, in the installer's words (e.g. the disc could not be read).
            if (!ok && !summary.detail.empty()) ImGui::TextColored(dim_text, "(%s)", summary.detail.c_str());
            if (ok) {
                ImGui::Text(tr(SourceFiles), summary.file_count, gigabytes(summary.total_bytes));
                ImGui::Dummy(ImVec2(0, 2 * scale));
                ImGui::TextColored(dim_text, "%s", tr(InstallDestination));
                ImGui::TextWrapped("%s", utf8(game_directory()).c_str());
                const uint64_t needed = sfr::install_space_needed(summary);
                ImGui::TextColored(available >= needed ? dim_text : warning_text, tr(FreeSpace),
                                   gigabytes(available), gigabytes(needed));
                if (available < needed) ImGui::TextColored(warning_text, "%s", tr(NotEnoughSpace));
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
        }
        if (install_cancelled || !install_error.empty()) {
            ImGui::Dummy(ImVec2(0, 4 * scale));
            ImGui::SetCursorPosX(x);
            ImGui::PushTextWrapPos(size.x - margin * scale);
            if (install_cancelled)
                ImGui::TextColored(dim_text, "%s", wrapped(tr(InstallCancelledText), room_to(size.x - margin * scale)).c_str());
            else ImGui::TextColored(warning_text, "%s %s", tr(InstallFailed), install_error.c_str());
            ImGui::PopTextWrapPos();
        }
        guide(size, {{Prompt::confirm, GuideSelect}, {Prompt::back, files_ready() ? GuideBack : GuideQuit}});
        const int pressed = actions(size, {{tr(Later), false}, {tr(Install), true}}, source.empty() ? -1 : 1, !source_installable());
        if (pressed == 0) set_page(Page::Settings);
        if (pressed == 1) start_install();
    }

    void installing_page(ImVec2 size) {
        sfr::InstallStage stage;
        uint64_t done, total;
        std::string item;
        std::chrono::steady_clock::time_point copy_started;
        {
            std::lock_guard hold(installation->lock);
            stage = installation->stage;
            done = installation->done;
            total = installation->total;
            item = installation->item;
            copy_started = installation->copy_started;
        }
        // Copying is most of the work; decoding the code takes the rest.
        float target = 0.0f;
        if (stage == sfr::InstallStage::copying) target = total ? 0.95f * float(double(done) / double(total)) : 0.0f;
        else if (stage == sfr::InstallStage::decoding) target = 0.96f;
        else if (stage == sfr::InstallStage::finishing) target = done ? 1.0f : 0.99f;
        shown_progress = approach(shown_progress, target, 10.0f);

        const Text label = stage == sfr::InstallStage::checking ? StageChecking
            : stage == sfr::InstallStage::copying ? StageCopying
            : stage == sfr::InstallStage::decoding ? StageDecoding : StageFinishing;
        page_heading(tr(label));
        ImGui::Dummy(ImVec2(0, 26 * scale));

        // The bar: a track of segments, the filled part lit with a light
        // sweeping through it and a bright head.
        const float x = margin * scale + slide();
        const float width = size.x - margin * scale * 2, height = 22 * scale;
        ImGui::SetCursorPosX(x);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(width, height));
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const float t = float(ImGui::GetTime());
        draw->AddRectFilled(at, ImVec2(at.x + width, at.y + height), IM_COL32(255, 255, 255, 18), height * 0.5f);
        const float filled = (std::max)(height, width * shown_progress);
        draw->AddRectFilled(at, ImVec2(at.x + filled, at.y + height), color(accent, 1.0f), height * 0.5f);
        draw->PushClipRect(at, ImVec2(at.x + filled, at.y + height), true);
        for (float s = at.x - height + std::fmod(t * 40 * scale, 18 * scale); s < at.x + filled; s += 18 * scale)
            draw->AddQuadFilled(ImVec2(s, at.y + height), ImVec2(s + 8 * scale, at.y + height), ImVec2(s + 8 * scale + height * 0.6f, at.y),
                                ImVec2(s + height * 0.6f, at.y), IM_COL32(255, 255, 255, 22));
        const float sweep = std::fmod(t * 0.6f, 1.0f) * (filled + 120 * scale) - 60 * scale;
        draw->AddRectFilledMultiColor(ImVec2(at.x + sweep, at.y), ImVec2(at.x + sweep + 60 * scale, at.y + height),
                                      IM_COL32(255, 255, 255, 0), IM_COL32(255, 255, 255, 90),
                                      IM_COL32(255, 255, 255, 90), IM_COL32(255, 255, 255, 0));
        draw->PopClipRect();
        for (int ring = 3; ring >= 1; --ring)
            draw->AddCircleFilled(ImVec2(at.x + filled - height * 0.5f, at.y + height * 0.5f), height * 0.5f + ring * 4 * scale,
                                  color(cyan, 0.10f), 24);
        draw->AddCircleFilled(ImVec2(at.x + filled - height * 0.5f, at.y + height * 0.5f), height * 0.32f, IM_COL32(255, 255, 255, 230), 24);

        ImGui::Dummy(ImVec2(0, 10 * scale));
        ImGui::SetCursorPosX(x);
        ImGui::PushFont(fonts.title);
        ImGui::Text("%d%%", int(shown_progress * 100.0f + 0.5f));
        ImGui::PopFont();
        if (stage == sfr::InstallStage::copying && total) {
            ImGui::SameLine(0, 18 * scale);
            const float info_y = ImGui::GetCursorPosY() + 12 * scale;  // on the percentage's baseline
            ImGui::SetCursorPosY(info_y);
            ImGui::TextColored(dim_text, "%.2f / %.2f GB", gigabytes(done), gigabytes(total));
            const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - copy_started).count();
            if (seconds > 1.5 && done > 0) {
                const int left = int(seconds * double(total - done) / double(done) + 0.5);
                ImGui::SameLine(0, 24 * scale);
                ImGui::SetCursorPosY(info_y);
                ImGui::TextColored(dim_text, tr(Remaining), left / 60, left % 60);
            }
        }
        ImGui::SetCursorPosX(x);
        ImGui::TextColored(dim_text, "%s", item.c_str());

        guide(size, {{Prompt::back, GuideCancel}});
        ImGui::BeginDisabled(installation->cancel.load());
        const int pressed = actions(size, {{tr(Cancel), false}}, 0);
        ImGui::EndDisabled();
        if (pressed == 0) ask(Question::cancel_install);
        if (installation->finished) finish_install();
    }

    void installed_page(ImVec2 size) {
        // A tick in a ring that draws itself, and rings spreading out.
        const float since = float(ImGui::GetTime() - installed_at);
        const float x = margin * scale + slide();
        const ImVec2 centre(x + 34 * scale, content_top() + 60 * scale);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        for (int i = 0; i < 3; ++i) {
            const float p = std::clamp((since - i * 0.18f) / 1.2f, 0.0f, 1.0f);
            if (p > 0.0f && p < 1.0f)
                draw->AddCircle(centre, 30 * scale + p * 140 * scale, color(cyan, (1.0f - p) * 0.6f), 64, 3 * scale * (1.0f - p) + 1);
        }
        const float ring = ease_out(since / 0.5f);
        draw->PathArcTo(centre, 30 * scale, -1.5708f, -1.5708f + 6.2832f * ring, 48);
        draw->PathStroke(color(ImVec4(0.45f, 0.90f, 0.55f, 1), 1.0f), 0, 4 * scale);
        const float tick = ease_out((since - 0.3f) / 0.35f);
        if (tick > 0.0f) {
            const ImVec2 a(centre.x - 13 * scale, centre.y + 1 * scale), b(centre.x - 3 * scale, centre.y + 11 * scale),
                c(centre.x + 15 * scale, centre.y - 10 * scale);
            const float first = std::min(1.0f, tick * 2.0f), second = std::max(0.0f, tick * 2.0f - 1.0f);
            draw->AddLine(a, ImVec2(a.x + (b.x - a.x) * first, a.y + (b.y - a.y) * first), IM_COL32(255, 255, 255, 255), 4 * scale);
            if (second > 0.0f) draw->AddLine(b, ImVec2(b.x + (c.x - b.x) * second, b.y + (c.y - b.y) * second), IM_COL32(255, 255, 255, 255), 4 * scale);
        }
        ImGui::SetCursorPos(ImVec2(x + 90 * scale, content_top() + 34 * scale));
        ImGui::PushFont(fonts.heading);
        ImGui::TextUnformatted(tr(InstalledTitle));
        ImGui::PopFont();
        ImGui::SetCursorPosX(x + 90 * scale);
        ImGui::PushTextWrapPos(size.x - margin * scale);
        ImGui::TextColored(dim_text, "%s", wrapped(tr(InstalledText), room_to(size.x - margin * scale)).c_str());
        ImGui::PopTextWrapPos();
        guide(size, {{Prompt::confirm, GuideSelect}, {Prompt::back, GuideBack}});
        const int pressed = actions(size, {{tr(OpenSettings), false}, {tr(StartGame), true}}, 1);
        if (pressed == 0) { tab = GeneralTab; set_page(Page::Settings); }
        if (pressed == 1) { set_page(Page::Settings); play(); }
    }

    // ------------------------------------------------ frame
    void configure_navigation() {
        // Mouse tab changes, installer pages, and starting the game can hide
        // the waiting row. Cancel it before configuring the next frame's nav.
        // capture_frame stays latched through the frame that accepted a binding.
        if (page != Page::Settings || tab != ControlsTab || leaving) capturing = -1;
        ImGuiIO& io = ImGui::GetIO();
        // While a control is waiting to be bound, the keys and the pad mean
        // "this one" and nothing else: navigation would otherwise take the
        // same press and move the focus away.
        if (capturing >= 0) io.ConfigFlags &= ~(ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad);
        else io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    }

    void frame() {
        ImGuiIO& io = ImGui::GetIO();
        input = last_input(input);
        capture_frame = capturing >= 0;
        appear = leaving ? approach(appear, 0.0f, 9.0f) : approach(appear, 1.0f, 4.5f);
        page_fade = approach(page_fade, 1.0f, 7.0f);
        if (leaving && appear < 0.03f) launch_now();
        poll_online_check();
        poll_update_check();
        draw_backdrop(ImGui::GetBackgroundDrawList(), io.DisplaySize, float(ImGui::GetTime()), scale);

        const Text bar = page == Page::Settings ? BarSettings : page == Page::Stopped ? BarStopped
                       : page == Page::Installing ? BarInstalling : BarInstaller;
        const bool update_shown = page != Page::Installing && update_available();
        bars(io.DisplaySize, tr(bar), page == Page::Installing,
             language_button_width() + (update_shown ? update_button_width() + 12 * scale : 0.0f));

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ease_out(appear) * (0.25f + 0.75f * ease_out(page_fade)));
        ImGui::Begin("launcher", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
        language_button(io.DisplaySize);
        if (update_shown) update_button(io.DisplaySize);
        switch (page) {
        case Page::Settings: settings_page(io.DisplaySize); break;
        case Page::Stopped: stopped_page(io.DisplaySize); break;
        case Page::Install: install_page(io.DisplaySize); break;
        case Page::Installing: installing_page(io.DisplaySize); break;
        case Page::Installed: installed_page(io.DisplaySize); break;
        }
        const bool asking = question != Question::none;
        question_box(io.DisplaySize);
        // B or Escape goes back when nothing else (an open list, a text
        // field, a question) takes it.
        // (and Android's back button)
        const bool back_pressed = ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) ||
                                  ImGui::IsKeyPressed(ImGuiKey_AppBack, false);
        if (!capture_frame && back_pressed && !asking && question == Question::none && !leaving && !ImGui::IsAnyItemActive() &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
            back();
        ImGui::End();
        ImGui::PopStyleVar();

        // A soft tick whenever the keyboard or pad moves the focus.
        const ImGuiID nav = GImGui->NavId;
        if (nav != last_nav && last_nav != 0 && nav != 0 && nav_visible() && !focus_start) ::play(sfr::UiSound::move);
        last_nav = nav;
    }
};

}

#ifdef _WIN32
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    Launcher launcher;
    sounds = &launcher.ui_sounds;
    launcher.directory = sfr::launcher::launcher_directory();
    sfr::launcher::register_install(launcher.directory);
    launcher.settings_file = launcher.directory / L"settings.ini";
    launcher.log_file = launcher.directory / L"game.log";
    launcher.runtime_root = sfr::find_runtime_root(launcher.directory);
    launcher.settings = sfr::load_launcher_settings(launcher.settings_file);
    apply_language(launcher.settings.language);
    launcher.ui_sounds.enabled = launcher.settings.ui_sounds;
    if (launcher.settings.image_directory.empty())
        launcher.settings.image_directory = sfr::default_image_directory(launcher.directory);
    if (launcher.settings.asset_directory.empty())
        launcher.settings.asset_directory = sfr::default_asset_directory(launcher.directory);
    // First run (or the files are gone): the installer comes first.
    if (!launcher.files_ready()) launcher.page = Page::Install;
    {
        // Every mode the primary display reports (a sized window can be any of
        // them, whatever the desktop is set to now).
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        for (DWORD index = 0; EnumDisplaySettingsW(nullptr, index, &mode); ++index) {
            if (mode.dmPelsWidth < 640 || mode.dmPelsHeight < 360) continue;
            const sfr::WindowSize size{mode.dmPelsWidth, mode.dmPelsHeight};
            if (!std::any_of(launcher.reported_sizes.begin(), launcher.reported_sizes.end(),
                             [&](const auto& s) { return s.width == size.width && s.height == size.height; }))
                launcher.reported_sizes.push_back(size);
        }
    }
    launcher.desktop_width = uint32_t(GetSystemMetrics(SM_CXSCREEN));
    launcher.desktop_height = uint32_t(GetSystemMetrics(SM_CYSCREEN));
    // No window size saved yet: the desktop's (the settings say so from now on).
    sfr::apply_default_window_size(launcher.settings, launcher.desktop_width, launcher.desktop_height);

    WNDCLASSEXW window_class{sizeof(window_class)};
    window_class.style = CS_CLASSDC;
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
    // The program's icon (src/app_icon.rc), or the drawn one without it.
    auto icon = [](int size) {
        if (HANDLE loaded = LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, 0))
            return static_cast<HICON>(loaded);
        return make_icon(size);
    };
    window_class.hIcon = icon(GetSystemMetrics(SM_CXICON));
    window_class.hIconSm = icon(GetSystemMetrics(SM_CXSMICON));
    window_class.lpszClassName = L"SfrLauncher";
    RegisterClassExW(&window_class);

    // Sized for the monitor's scale, centred on it.
    const POINT origin{0, 0};
    const HMONITOR monitor = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    const UINT dpi = GetDpiForSystem();
    launcher.scale = float(dpi) / 96.0f;
    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT bounds{0, 0, LONG(1120 * launcher.scale), LONG(700 * launcher.scale)};
    AdjustWindowRectExForDpi(&bounds, style, FALSE, 0, dpi);
    const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    const RECT& work = info.rcWork;
    HWND window = CreateWindowExW(0, window_class.lpszClassName, L"Free Riders Recompiled", style,
                                  work.left + (work.right - work.left - width) / 2,
                                  work.top + (work.bottom - work.top - height) / 2, width, height,
                                  nullptr, nullptr, instance, nullptr);
    if (!window || !create_device(window)) {
        MessageBoxW(nullptr, L"Direct3D 11 is not available.", L"Free Riders Recompiled", MB_ICONERROR);
        return 1;
    }
    sfr::launcher::set_owner_window(window);
    launcher.show_window = [window](bool shown) {
        ShowWindow(window, shown ? SW_SHOW : SW_HIDE);
        if (shown) SetForegroundWindow(window);
    };
    DragAcceptFiles(window, TRUE);
    // No input method: a Chinese or Japanese IME would take Q, E and the
    // other letter keys before the launcher sees them.
    ImmAssociateContextEx(window, nullptr, 0);
    if (int count = 0; LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count)) {
        if (count >= 2) dropped = fs::path(arguments[1]);
        LocalFree(arguments);
    }
    ShowWindow(window, show);
    UpdateWindow(window);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    apply_style(launcher.scale);
    launcher.prepare_achievement_glyphs();
    launcher.fonts = load_fonts(launcher.scale);
    apply_language(launcher.settings.language);  // Chinese needs a font for it
    ImGui_ImplWin32_Init(window);
    ImGui_ImplDX11_Init(device, context);

    bool running = true;
    while (running) {
        if (launcher.game) {
            // Hidden while the game runs: sleep until it ends.
            HANDLE game = sfr::launcher::wait_handle(*launcher.game);
            if (MsgWaitForMultipleObjects(1, &game, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 &&
                !launcher.game_ended())
                running = false;
        }
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
            if (message.message == WM_QUIT) running = false;
        }
        if (!running || launcher.game) continue;
        if (close_clicked) {
            close_clicked = false;
            launcher.close_requested();
            if (launcher.quit_now) {
                launcher.quit_now = false;
                DestroyWindow(window);
            }
            continue;
        }
        if (dropped && launcher.page != Page::Installing) {
            launcher.open_install_page();
            launcher.use_source(*dropped);
            dropped.reset();
        }
        if (IsIconic(window)) { Sleep(16); continue; }

        io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        feed_sony_pad();
        launcher.configure_navigation();
        ImGui::NewFrame();
        launcher.frame();
        touch_input_frame(launcher.scale);
        trace_navigation();
        ImGui::Render();
        constexpr float clear[4] = {0, 0, 0, 1};
        context->OMSetRenderTargets(1, &target, nullptr);
        context->ClearRenderTargetView(target, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        // SFR_LAUNCHER_SHOTS=<directory> and SFR_LAUNCHER_SHOT_EVERY=<frames>:
        // the window every so many frames, as shot-<frame>.bmp (for unattended
        // tests, with SFR_LAUNCHER_INPUT_SCRIPT).
        if (static const char* shots = std::getenv("SFR_LAUNCHER_SHOTS"); shots && *shots) {
            static const int every = [] { const char* t = std::getenv("SFR_LAUNCHER_SHOT_EVERY"); return t ? std::max(1, std::atoi(t)) : 60; }();
            if (ImGui::GetFrameCount() % every == 0) save_back_buffer(std::string(shots) + "/shot-" + std::to_string(ImGui::GetFrameCount()) + ".bmp");
        }
        swap_chain->Present(1, 0);
        if (launcher.quit_now) {
            launcher.quit_now = false;
            DestroyWindow(window);
        }
    }
    launcher.abandon_install();
    sfr::save_launcher_settings(launcher.settings_file, launcher.settings);

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    destroy_device();
    DestroyWindow(window);
    CoUninitialize();
    return 0;
}
#else
// Linux and Android: an SDL window drawn with SDL's renderer. On Android the
// window fills the screen and the layout scales to it; SDL_main is the entry.
int main(int argc, char** argv) {
#ifdef __ANDROID__
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");  // back is the launcher's own Back
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#elif defined(SFR_IOS)
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#elif defined(__APPLE__)
    sfr::skip_window_restore_prompt();
#elif defined(__linux__)
    {
        // Wayland first, then X11, as the game (video_driver.h); the Test
        // option "Use X11" holds for the launcher too, from its next start.
        const auto saved = sfr::load_launcher_settings(sfr::launcher::launcher_directory() / "settings.ini");
        const auto x11 = saved.test_options.find("SFR_TEST_X11");
        sfr::choose_linux_video_driver(x11 == saved.test_options.end() ? nullptr : x11->second.c_str());
    }
#endif
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0) {
        std::fprintf(stderr, "SDL is not available: %s\n", SDL_GetError());
        return 1;
    }

    Launcher launcher;
    sounds = &launcher.ui_sounds;
    launcher.directory = sfr::launcher::launcher_directory();
    launcher.settings_file = launcher.directory / "settings.ini";
    launcher.log_file = launcher.directory / "game.log";
    launcher.runtime_root = sfr::find_runtime_root(launcher.directory);
    launcher.settings = sfr::load_launcher_settings(launcher.settings_file);
    apply_language(launcher.settings.language);
    launcher.ui_sounds.enabled = launcher.settings.ui_sounds;
#if defined(__linux__) && !defined(__ANDROID__)
    launcher.sync_application_menu();  // the menu entry follows where the launcher is
#endif
    if (launcher.settings.image_directory.empty())
        launcher.settings.image_directory = sfr::default_image_directory(launcher.directory);
    if (launcher.settings.asset_directory.empty())
        launcher.settings.asset_directory = sfr::default_asset_directory(launcher.directory);
    if (!launcher.files_ready()) launcher.page = Page::Install;
    SDL_DisplayMode desktop{};
    if (SDL_GetDesktopDisplayMode(0, &desktop) == 0) {
        launcher.desktop_width = uint32_t(desktop.w);
        launcher.desktop_height = uint32_t(desktop.h);
    }
    // No window size saved yet: the desktop's (the settings say so from now on).
    sfr::apply_default_window_size(launcher.settings, launcher.desktop_width, launcher.desktop_height);
    if (argc >= 2) dropped = fs::path(argv[1]);

#ifdef __ANDROID__
    SDL_Window* window = SDL_CreateWindow("Free Riders Recompiled", 0, 0, 0, 0,
                                          SDL_WINDOW_FULLSCREEN_DESKTOP | SDL_WINDOW_ALLOW_HIGHDPI);
#else
    // Sized for the display's scale (as the Windows launcher is), centred.
    float dpi = 96.0f;
    if (SDL_GetDisplayDPI(0, nullptr, &dpi, nullptr) != 0 || dpi < 96.0f) dpi = 96.0f;
    launcher.scale = std::min(dpi / 96.0f, 2.0f);
    SDL_Window* window = SDL_CreateWindow("Free Riders Recompiled", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                          int(1120 * launcher.scale), int(700 * launcher.scale), SDL_WINDOW_ALLOW_HIGHDPI);
#endif
    if (!window) {
        std::fprintf(stderr, "No launcher window: %s\n", SDL_GetError());
        return 1;
    }
    {
        // The launcher's icon, drawn (render_icon gives 0xAARRGGBB pixels).
        auto pixels = sfr::render_icon(64);
        if (SDL_Surface* icon = SDL_CreateRGBSurfaceWithFormatFrom(pixels.data(), 64, 64, 32, 64 * 4, SDL_PIXELFORMAT_ARGB8888)) {
            SDL_SetWindowIcon(window, icon);
            SDL_FreeSurface(icon);
        }
    }
    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) {
        std::fprintf(stderr, "No renderer: %s\n", SDL_GetError());
        return 1;
    }
#ifdef __ANDROID__
    {
        // The whole screen: the 1120 x 700 layout scaled to fit it.
        int width = 0, height = 0;
        SDL_GetRendererOutputSize(renderer, &width, &height);
        launcher.scale = sfr::launcher::layout_scale(float(width), float(height));
    }
#elif defined(SFR_IOS)
    // The window measures points, three pixels each on an iPhone: the
    // launcher draws in pixels instead, as on Android, inside the safe area
    // (the Dynamic Island and the home indicator stay clear). Issue #185.
    const auto fit_screen = [window, &renderer] {
        int pixel_width = 0, pixel_height = 0, point_width = 0, point_height = 0;
        SDL_GetRendererOutputSize(renderer, &pixel_width, &pixel_height);
        SDL_GetWindowSize(window, &point_width, &point_height);
        return sfr::launcher::fit_screen(pixel_width, pixel_height, point_width, point_height,
                                         sfr::launcher::ios_safe_area());
    };
    sfr::launcher::ScreenFit screen = fit_screen();
    launcher.scale = screen.scale;
    SDL_Log("launcher screen %.0fx%.0f at %.0f,%.0f pixels, %.2f pixels a point", screen.width, screen.height, screen.x,
            screen.y, screen.pixels_per_point);
#endif
    launcher.show_window = [window](bool shown) {
#ifndef __ANDROID__  // there the game is another activity in front
        if (shown) { SDL_ShowWindow(window); SDL_RaiseWindow(window); }
        else SDL_HideWindow(window);
#else
        (void)window;
        (void)shown;
#endif
    };

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    apply_style(launcher.scale);
    // The fonts and their texture, never drawn without one (issue #232: a
    // font atlas that did not build left none, and ImGui crashed). When the
    // texture cannot be made: the next font sets, then SDL's software renderer.
    const auto make_font_texture = [&]() -> bool {
        SDL_RendererInfo info{};
        SDL_GetRendererInfo(renderer, &info);
        ImGui_ImplSDLRenderer2_Init(renderer);
        for (auto from = sfr::launcher::FontSet::system;;) {
            launcher.fonts = load_fonts(launcher.scale, info.max_texture_width, info.max_texture_height, from);
            apply_language(launcher.settings.language);  // Chinese needs a font for it
            const bool made = io.Fonts->IsBuilt() && ImGui_ImplSDLRenderer2_CreateFontsTexture();
            SDL_Log("launcher renderer=%s max_texture=%dx%d font_atlas=%dx%d fonts=%s scale=%.2f%s%s", info.name,
                    info.max_texture_width, info.max_texture_height, io.Fonts->TexWidth, io.Fonts->TexHeight,
                    sfr::launcher::font_set_name(launcher.fonts.set), launcher.scale, made ? "" : " no font texture: ",
                    made ? "" : SDL_GetError());
            if (made) return true;
            if (launcher.fonts.set == sfr::launcher::FontSet::builtin) break;
            from = sfr::launcher::FontSet(int(launcher.fonts.set) + 1);
        }
        ImGui_ImplSDLRenderer2_Shutdown();
        return false;
    };
    launcher.prepare_achievement_glyphs();
    bool font_texture = make_font_texture();
#if !defined(__ANDROID__) && !defined(SFR_IOS)
    if (!font_texture) {
        SDL_RendererInfo info{};
        SDL_GetRendererInfo(renderer, &info);
        if (!(info.flags & SDL_RENDERER_SOFTWARE)) {
            SDL_Log("launcher: trying SDL's software renderer");
            SDL_DestroyRenderer(renderer);
            renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
            font_texture = renderer && make_font_texture();
        }
    }
#endif
    if (!font_texture) {
        std::fprintf(stderr, "The launcher cannot draw its text: %s\n", SDL_GetError());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Free Riders Recompiled",
                                 "The launcher cannot draw its text on this system's renderer.", window);
        return 1;
    }
    ImGui_ImplSDL2_InitForSDLRenderer(window, renderer);
#if defined(__ANDROID__) || defined(SFR_IOS)
    ImGui::GetPlatformIO().Platform_SetImeDataFn = nullptr;  // follow_text_input places it
#endif
    picture_renderer = renderer;

    bool running = true;
    while (running) {
        if (launcher.game) {
            // While the game runs: wait for it, keeping the window answered.
            SDL_Event event;
            while (SDL_PollEvent(&event)) sfr::launcher::handle_event(&event);
            if (launcher.game->exit_code()) {
                if (!launcher.game_ended()) running = false;
            } else {
                SDL_Delay(50);
            }
            continue;
        }
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
#ifdef SFR_IOS
            // Points to the launcher's pixels.
            const auto to_pixels = [&screen](int& x, int& y) {
                x = int(std::lround(float(x) * screen.pixels_per_point - screen.x));
                y = int(std::lround(float(y) * screen.pixels_per_point - screen.y));
            };
            if (event.type == SDL_MOUSEMOTION) to_pixels(event.motion.x, event.motion.y);
            if (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP)
                to_pixels(event.button.x, event.button.y);
#endif
            ImGui_ImplSDL2_ProcessEvent(&event);
            sfr::launcher::handle_event(&event);
            if (event.type == SDL_QUIT ||
                (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE))
                close_clicked = true;
            if (event.type == SDL_DROPFILE) {
                dropped = fs::path(event.drop.file);
                SDL_free(event.drop.file);
            }
        }
        if (close_clicked) {
            close_clicked = false;
            launcher.close_requested();
            if (launcher.quit_now) running = false;
            continue;
        }
        if (dropped && launcher.page != Page::Installing) {
            launcher.open_install_page();
            launcher.use_source(*dropped);
            dropped.reset();
        }
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) { SDL_Delay(16); continue; }

        // SDL still requires this flag to poll buttons for binding capture.
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
#ifdef SFR_IOS
        screen = fit_screen();  // the safe area moves when the phone turns over
        io.DisplaySize = ImVec2(screen.width, screen.height);
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        {
            int pixel_width = 0, pixel_height = 0;
            SDL_GetRendererOutputSize(renderer, &pixel_width, &pixel_height);
            screen_bleed = ImVec4(screen.x, screen.y, float(pixel_width) - screen.x - screen.width,
                                  float(pixel_height) - screen.y - screen.height);
        }
#endif
        feed_sony_pad();
        launcher.configure_navigation();
        ImGui::NewFrame();
        launcher.frame();
        touch_input_frame(launcher.scale);
        trace_navigation();
        ImGui::Render();
#ifdef __ANDROID__
        follow_text_input(ImVec2(0, 0), 1.0f);
#elif defined(SFR_IOS)
        follow_text_input(ImVec2(screen.x, screen.y), screen.pixels_per_point);
#endif
#ifdef SFR_IOS
        {
            // Into the safe area: SDL's renderer backend resets the viewport,
            // so the vertices and clip rectangles move instead.
            ImDrawData* draw_data = ImGui::GetDrawData();
            const ImDrawList* backdrop = ImGui::GetBackgroundDrawList();
            const ImVec2 full(screen.x + screen.width + screen_bleed.z, screen.y + screen.height + screen_bleed.w);
            for (ImDrawList* list : draw_data->CmdLists) {
                for (ImDrawVert& vertex : list->VtxBuffer) {
                    vertex.pos.x += screen.x;
                    vertex.pos.y += screen.y;
                }
                for (ImDrawCmd& command : list->CmdBuffer) {
                    command.ClipRect.x += screen.x;
                    command.ClipRect.y += screen.y;
                    command.ClipRect.z += screen.x;
                    command.ClipRect.w += screen.y;
                    if (list == backdrop) command.ClipRect = ImVec4(0, 0, full.x, full.y);  // the whole screen
                }
            }
            draw_data->DisplaySize = full;
        }
#endif
        SDL_RenderSetScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), renderer);
        // SFR_LAUNCHER_SCREENSHOT=<file.bmp>: the 120th frame, once the page
        // has slid in (a debugging aid).
        if (static const char* shot = std::getenv("SFR_LAUNCHER_SCREENSHOT"); shot && ImGui::GetFrameCount() == 120) {
            int width = 0, height = 0;
            SDL_GetRendererOutputSize(renderer, &width, &height);
            if (SDL_Surface* surface = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32, SDL_PIXELFORMAT_ARGB8888)) {
                if (SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, surface->pixels, surface->pitch) == 0)
                    SDL_SaveBMP(surface, shot);
                SDL_FreeSurface(surface);
            }
        }
        SDL_RenderPresent(renderer);
        // SFR_LAUNCHER_AUTOPLAY=1: press Start at the 150th frame (for unattended tests).
        if (static const char* autoplay = std::getenv("SFR_LAUNCHER_AUTOPLAY");
            autoplay && *autoplay == '1' && ImGui::GetFrameCount() == 150 && launcher.page == Page::Settings)
            launcher.play();
        // SFR_LAUNCHER_PICK=1: open the disc image picker at the 120th frame
        // of the Install page (for tests on a Simulator, which has no taps).
        if (static const char* pick = std::getenv("SFR_LAUNCHER_PICK");
            pick && *pick == '1' && ImGui::GetFrameCount() == 120 && launcher.page == Page::Install)
            launcher.choose_source(false);
        if (launcher.quit_now) running = false;
    }
    launcher.abandon_install();
    sfr::save_launcher_settings(launcher.settings_file, launcher.settings);

    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
#ifdef __ANDROID__
    // A fresh process next time (the activity would otherwise reuse this one).
    _exit(0);
#endif
    return 0;
}
#endif
