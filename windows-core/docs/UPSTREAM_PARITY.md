# Windows 效能核心與上游 v0.10.78 功能對等表

> 作者的逐項決定（要重建、不保留、新 core 已有更好做法）整理在 [HANDOFF.md](HANDOFF.md)；兩者有出入時以 HANDOFF.md 為準。

## 比較基準與判讀方式

- 上游：本機 `upstream` 副本，HEAD `5668e6c04509d5c4e9c70876c4fe94d638d126a3`；版本常數為 0.10.78（上游 `scripts/package_android.py:25`），最後一則 release note 為超寬 World Grand Prix 任務修正（上游 `README.md:345`）。
- 我們：`wt-time`，分支 `time-pacing`，HEAD `a0f6b51d69511ac7ce00a874f62ab97204036b1b`。以上分支與提交以唯讀 Git 指令核對。
- 下表「上游」欄的路徑相對於上游 repo；「我們」欄相對於我們 repo。示範包唯一例外以我們 repo 的相對路徑 `../dist/SFR-Core-intb1-20261108/play_tp.ps1` 引用；它是外部包裝佐證，不是提交內的實作。
- 「有」只表示讀到實作；「部分」表示介面、行為或格式有差異；「沒有（推測）」表示針對 `src/`、相關設定及產生腳本搜尋未找到實作，不是執行證明；「未測」表示本次未驗證實際行為。所有項目本次均未建置、未執行遊戲或硬體測試。舊報告的既有測試紀錄不等於本提交已通過。
- 「必補」是交付新 Windows runtime 前須完成的整合或驗證，不代表要在本次修改程式。「可不做」可能表示沿用上游即可，不表示刪除上游功能。建議整合位置屬「推測／交付建議」。

## 已定決策（需求，不是已完成聲明）

1. Windows D3D12 以 **60 Hz 邏輯＋依每次螢幕 refresh 排程插值**為主要高幀率路徑；沿用現有 `CORE_LIVE_INTERP`，不是以邏輯倍率取代（我們 `src/live/backend.cpp:502`、`src/live/device.cpp:1168`）。
2. 邏輯 x2／x3 僅列 Test、僅單人；連線時退回 60 Hz。現況還允許 x4、同機多人，且倍率中途遇到 session 會拋例外，**尚不符合決策**（我們 `src/logic_rate.h:13`、`src/logic_rate.h:35`、`docs/LOGIC_RATE_X34.md:21`）。
3. 提供 SSE4.2 版本。現有全域編譯選項是 Sandy Bridge，**不能宣稱已提供無 AVX 核心**（我們 `CMakeLists.txt:8`）。
4. 沒有 D3D12／SM6 的機器沿用上游 D3D11 runtime；不是在本核心新增 D3D11。核心目前只選 null／D3D12／WARP，WARP 不是上游 D3D11 退回路徑（我們 `src/live/backend.cpp:747`；上游 `README.md:350`）。

## 連線

| 功能 | 上游（出處 path:line） | 我們（有／部分／沒有／未測，出處 path:line） | 交付影響 | 備註 |
| --- | --- | --- | --- | --- |
| Xbox LIVE 相容服務、開房／搜尋／加入／比賽／回房 | 專案自有服務，不是官方 Xbox 服務；文件記錄雙實例完成比賽及回房（`docs/xbox-live.md:57`、`docs/xbox-live.md:74`） | 沒有：登入只回報離線 state 1；XGI 訊息只接受少數使用者／成就訊息，session 訊息會失敗（`src/guest_services.cpp:732`、`src/guest_services.cpp:831`）；缺匯入時明確拋例外（`src/imports.cpp:681`） | 必補 | 移植或接回上游 client、service、session、XNet、虛擬 socket、通知等完整鏈；`src/live/` 是圖形實作，不是連線功能（`src/live/backend.cpp:747`）。 |
| Host／server／房間密碼／重連 | Host 或 server；失敗後每 5 秒重試；密碼錯誤不重試（`docs/xbox-live.md:117`、`docs/xbox-live.md:132`） | 沒有（推測）：未找到 `SFR_LIVE_*` 讀取，現有訊息分派不含連線 session（`src/guest_services.cpp:832`） | 必補 | 沿用上游協定與逾時／斷線處理，不要只補設定入口。密碼是明文 hex 傳輸的房間通行碼（上游 `docs/xbox-live.md:143`）。 |
| 線上身分與離線存檔分離、UDP token | online name 不改存檔；每安裝有 live-id 與線上 XUID；有 UDP 登記 token（`docs/xbox-live.md:41`、`docs/xbox-live.md:147`、`docs/xbox-live.md:165`） | 部分：只有以名稱雜湊的離線 XUID（`src/local_profile.cpp:7`） | 必補 | 接回上游線上身分時必須維持原離線存檔 owner。 |
| 雲端伺服器與啟動器連線測試 | Docker／獨立 server；啟動器先 PING／密碼檢查（`docs/xbox-live.md:46`、`docs/xbox-live.md:126`） | 沒有（推測）：核心只有離線登入路徑（`src/guest_services.cpp:732`） | 可不做 | server 與啟動器保留上游；核心端協定仍屬必補。 |
| 排行榜、排名仲裁、語音聊天 | 文件列為未完成／stub：0 Entries、無耳麥（`docs/xbox-live.md:204`） | 未測；缺完整 session 路徑（`src/guest_services.cpp:832`） | 可不做 | 不把上游尚未提供的功能當成此次交付承諾；文件狀態不代表本次重測。 |

## 存檔與玩家設定檔

| 功能 | 上游（出處 path:line） | 我們（有／部分／沒有／未測，出處 path:line） | 交付影響 | 備註 |
| --- | --- | --- | --- | --- |
| 本機登入、名稱、XUID、存檔目錄 | 啟動器開啟 profile；改名會換 owner；目錄相對啟動器（`docs/saves.md:9`、`docs/saves.md:12`、`docs/saves.md:28`） | 有，但只讀 `CORE_PROFILE`／`CORE_PROFILE_NAME`／`CORE_SAVE_DIRECTORY` 與 ini；profile 預設 0（`src/local_profile.cpp:7`、`src/local_profile.cpp:16`、`src/local_profile.cpp:23`） | 必補 | 啟動器環境轉接必須保留既有名稱與絕對存檔目錄；不能依核心執行檔的新位置默默另開存檔。 |
| 遊戲存檔套件與格式 | `save/<XUID>/<類型>/<檔名>/`，SfrAllData／SrnData／SrnGhostData（`docs/saves.md:21`） | 有相同主要套件布局；staging、flush／replace（`src/content_files.cpp` 的套件 staging、flush／replace 實作） | 必補 | **未測互通**：交付驗證須做上游→核心→上游讀寫，涵蓋紀錄、解鎖、ghost 及 sidecar；不可只憑路徑相同宣稱相容。 |
| 遊戲資產唯讀、存檔安全 | sav 可寫，其餘遊戲路徑唯讀（`docs/saves.md:33`） | 有：資產 mount containment，寫入以暫存檔 flush 後替換（`src/guest_files.cpp:145`、`src/guest_files.cpp:170`、`src/content_files.cpp:294`） | 可不做 | 保留現有驗證與失敗處理；此項不需為對等而重寫。 |
| 成就持久化互通 | `achievements.txt`，id＝首次 UTC 時間（`docs/saves.md:43`） | 部分：存到 `achievements.json`，原子替換（`src/achievements.cpp:190`、`src/achievements.cpp:320`） | 必補 | 上游啟動器仍讀 txt；統一格式或雙向相容，保留首次時間。只搬遊戲 `.sav` 不能解決成就顯示／延續。 |
| 2P 訪客設定檔 | 2P 無登入設定檔，直接回答沒有身分（`docs/two-players.md:14`） | 部分／未測：SAVE1 僅 slot 0 登入，其餘 signed out（`src/guest_services.cpp`） | 必補 | 同雙人驗證：確保不把 2P 寫入成 1P owner，且沒有長時間身分等待。 |

## 輸入

| 功能 | 上游（出處 path:line） | 我們（有／部分／沒有／未測，出處 path:line） | 交付影響 | 備註 |
| --- | --- | --- | --- | --- |
| XInput、PlayStation HID、裝置選擇、震動 | Windows 支援 XInput 與 PS HID；震動只有 XInput（`docs/two-players.md:29`） | 部分：動態載入 XInput、固定取 port 0／1；震動函式只回狀態（`src/input_script.cpp:153`、`src/input_script.cpp:162`、`src/input_script.cpp:183`、`src/guest_services.cpp:762`） | 必補 | 需保留上游可用手把、指定裝置與震動；不能把「有 XInput」當成裝置完全對等。 |
| 鍵盤綁定、每人輸入來源、手把重綁 | 可分配兩人裝置／按鍵（`docs/two-players.md:3`；`src/launcher_settings.cpp:532`） | 部分：直接讀 `SFR_PLAYER1_KEYS`／ini `player1_keys`；1P 鍵盤與 XInput 合併（`src/input_bindings.cpp:156`、`src/input_script.cpp:189`） | 必補 | 1P 鍵盤已接；2P 鍵盤、pad mapping、依名稱選手把未找到（推測），逐項見設定表。須啟用 `CORE_INPUT_LIVE=1`（`src/input_script.cpp:258`）。 |
| 滑鼠選單游標 | 移動後停留選取，不動不搶手把（`docs/touch-cursor.md:29`） | 有：WM_MOUSEMOVE／左鍵與 menu pointer（`src/live/device.cpp:821`、`src/live/menu_pointer.h:31`）；平滑選項（`src/nui_hooks.cpp:898`） | 建議 | 未測頁面切換、超寬與手把接手；不能用滑鼠成功推論觸控成功。 |
| Windows 觸控游標／畫面按鈕 | Windows 也有觸控按鈕（`README.md:204`），指標行為見 `docs/touch-cursor.md:10` | 沒有（推測）：目前滑鼠路徑刻意排除 touch-made 訊息（`src/live/device.cpp:824`、`src/live/device.cpp:835`），未找到 WM_TOUCH／WM_POINTER 對應 | 必補 | 這是 Windows 既有功能，不屬於「其他平台留上游」而可略過的範圍。 |
| 雙人分割、角色／Gear 選擇、Tag／Relay | 獨立輸入、訪客、斷線重接；已記錄選角到分割比賽（`docs/two-players.md:14`、`docs/two-players.md:16`；`README.md:146`） | 部分：第二支手把偵測／加入、relay swap、tag hands hook 已有（`src/input_script.cpp:135`、`src/input_script.cpp:168`、`src/nui_hooks.cpp:79`、`src/nui_hooks.cpp:1134`） | 必補 | 實機未測，須覆蓋 2P Gear 確認、Tag 牽手、Relay 交接、暫停、斷線重接與超寬；高邏輯倍率應排除雙人。 |
| Kinect v1／v2 與深度視圖 | v1／v2 選擇、ideal／fit／sensor 及調整（`src/launcher_settings.h:128`、`src/launcher_settings.h:151`；`docs/camera-input.md:17`） | 有／未測：沿用感測器模組；CORE 或 SFR_CAMERA=kinect，SDK DLL、model／depth 參數直接讀取（`src/kinect/README.md:6`、`src/nui_kinect.cpp:43`、`src/kinect/kinect_v2_depth.cpp:189`） | 建議 | 保留既有硬體校準；選單 `CORE_KINECT_FILTER`／SMOOTHING 與上游毫米 deadband **不等價**（`src/nui_hooks.cpp:872`、`src/nui_hooks.cpp:916`）。 |
| Kinect 調整／預覽與故障路徑 | 感測器預覽、校準（`README.md:114`、`README.md:186`） | 有／未測：遊戲要求調整時用同一 sensor 開預覽（`src/nui_kinect.cpp:66`）；啟動失敗記原因（`src/nui_kinect.cpp:54`） | 建議 | v1、v2 各做追蹤中斷、重新取得、暫停手勢及雙人驗證。 |
| Webcam 體感、裝置／鏡像、手把接手 | MF＋姿勢估測、debug／調整；1P 手把優先 1.5 秒，過期 0.5 秒退回（`docs/camera-input.md:27`、`docs/camera-input.md:79`；`docs/two-players.md:22`） | 沒有（推測）：wanted 僅接受 kinect，`motion` 不會啟用（`src/nui_kinect.cpp:43`）；未找到 webcam capture／pose 實作 | 必補 | 保留上游 Windows webcam 功能與模型／runtime 包裝。 |

## 遊戲功能

| 功能 | 上游（出處 path:line） | 我們（有／部分／沒有／未測，出處 path:line） | 交付影響 | 備註 |
| --- | --- | --- | --- | --- |
| 成就解鎖、通知、圖示、進度、入口 | 50 項、本機保存、L3+R3／F1 開啟；無通知音效（`docs/achievements.md:3`、`docs/achievements.md:21`） | 有但介面不同：My Data／pause 預設入口，CORE_ACH_*、遊戲 UI 音效（`src/achievement_ui.cpp:44`、`docs/settings.ini.example:47`）；儲存格式不同見前表 | 必補 | 先統一資料，再保留上游入口／通知設定；我們的 UI 音效屬額外選項，不能推論與上游相同。 |
| Avatar 無模型仍可參賽 | initialize 一律成功；無模型顯示提醒、角色不畫但 gear／board 可用（`docs/avatar.md:37`） | 部分：initialize 固定 `0xffffffff`，body 固定 male（`src/avatar_imports.inc:3`、`src/avatar_imports.inc:6`） | 必補 | 此差異可能重現上游已修的 Now Loading 等待（推測，未測）。先修無模型路徑，不可只補檔案選擇 UI。 |
| 自訂 Avatar VRM／GLB、男女 body、動畫 | VRM0／1、GLB、每模型男女選擇，共用模型但每人獨立動作（`docs/vrm-avatar.md:9`、`docs/vrm-avatar.md:32`） | 沒有（推測）：現有匯入是 no-model 空 assets stub（`src/avatar_imports.inc:2`、`src/avatar_imports.inc:7`） | 必補 | 需接回模型載入、D3D12 繪製及遊戲動畫／手持物；現有空 assets stub 不可代替 v0.10.78 現況。 |
| Avatar awards | 已修領獎中止（`README.md:268`；`docs/achievements.md:53`） | 有完成訊息但沒有 inventory backend（`src/guest_services.cpp:815`） | 建議 | 未測 Tag／Relay 領獎後回流程；不可把成功 completion 當成實作 Xbox 服飾系統。 |
| 劇情長按略過、動畫播放、電影／logo 自動略過設定 | 劇情長按 START；電影 START／A／B／Back 半秒；logo 點按；獨立 skip_movies／skip_logos（`README.md:326`、`src/launcher_settings.cpp:452`） | 部分：劇情 X／Start 填 45 格 gauge（`src/nui_hooks.cpp:334`）；有 movie render／boot hold（`src/guest_services.cpp:914`、`src/guest_services.cpp:924`）；未找到兩個 SFR 自動略過開關（推測） | 必補 | 對齊設定與誤觸保護；`CORE_MOVIE_FINISHED` 是明示 EOF 診斷路徑，不等於 skip_movies（`README.md:73`）。 |
| CPU 難度 | Newbie／Easy／Normal／Hard，僅離線 Free Race（`README.md:324`） | 沒有（推測）：未找到難度變數／相關 hook；現有 patch helper 只是寫入資料（`src/patches/game_patches.cpp:6`） | 必補 | 沿用上游限制，不能影響 GP 或連線公平性。 |
| Super Sonic 保持滑板／全類型 | 兩個預設關閉開關；全類型只給玩家；連線停用（`README.md:304`、`README.md:310`） | 沒有（推測）：未找到兩個變數與對應 hook（現有一般 patch API：`src/patches/game_patches.cpp:6`） | 改由 Mod 載入 | 涉及遊戲功能改變，建議做成 Mod 接口後從 Mod 載入（見 HANDOFF.md 第 5 節）；移植包含磨軌修正；不可只切 flag 而遺漏遊戲路徑（上游 `README.md:312`）。 |
| 純色比賽載入畫面 | 可選黑底＋Now Loading，預設關閉（`README.md:332`、`src/launcher_settings.cpp:457`） | 沒有（推測）：只有啟動 shader 準備畫面／overlay（`src/live/device.cpp:496`、`docs/settings.ini.example:42`） | 必補 | 開機等待畫面不是比賽 plain loading。 |
| Mods／HedgeModManager | 檔案替換／新增／排序；不支援 XEX／DLL code mods；HMM 自己尚未列此遊戲（`docs/mods.md:3`、`docs/mods.md:24`、`docs/mods.md:72`、`docs/mods.md:81`） | 沒有（推測）：資產 resolver 直接查唯讀 game root，未找到 ModsDB／cpkredir loader（`src/guest_files.cpp:145`） | 必補 | 保留上游 launcher Mods 頁及 registry；核心補檔案查找優先序與新增檔案。大型語音包還有 sound heap 修正（上游 `docs/mods.md:49`）。 |
| 遊戲文字語言與獨立配音 | GAME_LANGUAGE auto／六種光碟語言；VOICE_LANGUAGE auto／en／ja，資產層轉址再查 mods（`docs/system-language.md:36`、`docs/system-language.md:45`） | 部分：console_language 固定 1（英語），XConfig 寫該常數（`src/local_profile.h:15`、`src/guest_services.cpp:786`）；成就語言及 boot UI 語言不能代替遊戲語言（`src/achievement_ui.cpp:51`、`src/boot2_state.h:141`） | 必補 | 補系統語言 fallback 與獨立配音；驗證日文資產的繁中 mod。 |
| 麥克風語音命令 | 主機語音辨識，可英語／繁中（`src/launcher_settings.h:165`） | 沒有（推測）：未找到 SFR_VOICE／speech recognizer；Kinect wanted 僅負責 sensor（`src/nui_kinect.cpp:43`） | 必補 | 手把合成選單命令不能當作麥克風語音辨識已支援。 |
| Kinect UI 隱藏、按鍵提示 | 無 camera 時可隱藏人形／sensor／mic；遊戲姿勢圖下方按鍵提示（`src/launcher_settings.h:169`、`src/launcher_settings.h:174`） | 沒有（推測）：未找到相應 SFR 讀取；現有 `CORE_HUD_TOGGLE` 只是另一路 HUD toggle（`src/nui_hooks.cpp:85`） | 必補 | 拍照模式操作提示不是一般比賽 pose/button prompts。 |
| 更新檢查 | 啟動器背景每小時、可關閉、只開下載頁，不自動安裝（`README.md:402`、`docs/update-notice.md:64`） | 沒有（推測）：核心 main 只有載入／啟動流程（`src/main.cpp:130`） | 可不做 | 沿用上游啟動器。Release note `README.md:330` 還寫每天，較新說明／設定寫每小時；文件有差異，勿複製舊頻率。 |
| 版本資訊／問題回報辨識 | 啟動器版本從發版常數產生；啟動 log 記選到哪個 CPU build（`CMakeLists.txt:1036`、`src/launcher_platform_win32.cpp:173`） | 部分：標題是 FPS／GPU／解析度統計；未找到正式版本資訊（推測）（`src/live/title_stats.h:37`） | 建議 | log／About 顯示上游版本＋核心 commit＋CPU／renderer，避免 D3D11 與新核心回報混淆。 |
| Photo Mode／截圖（我們額外功能） | 未測：本次讀到的功能清單未宣稱相同模式（`README.md:425`） | 有／未測：暫停入口、自由／環繞相機、畫質、截圖與機位選項（`docs/HANDOFF.md`、`src/live/backend.cpp`） | 建議 | 功能清單不是通過證據。保留現有功能即可，不列為上游缺陷。 |

## 畫面

| 功能 | 上游（出處 path:line） | 我們（有／部分／沒有／未測，出處 path:line） | 交付影響 | 備註 |
| --- | --- | --- | --- | --- |
| Render Size | Original 720 lines、輸出 25～300% 每 25%；縮放視窗後重畫（`README.md:437`、`README.md:332`） | 有但部分語意不同：CORE_RESOLUTION_SCALE／ini，CORE_RENDER_SCALE 為整數軸覆蓋，scale 啟動後固定（`src/live/backend.cpp:471`、`src/live/backend.cpp:479`；`README.md:44`） | 必補 | SFR_RENDER_SCALE 與 CORE_RENDER_SCALE **不是換前綴就相容**。應由啟動器 Render Size 對到 CORE_RESOLUTION_SCALE；拖曳視窗後內部大小跟隨行為須核對。 |
| Auto 超寬／固定 16:9／比例限制 | Auto hor+、UI edge／center；低比例螢幕 letterbox（`README.md:473`、`README.md:302`） | 有：CORE_ASPECT_RATIO auto／16:9、CORE_ASPECT_OVERRIDE、UI_ALIGN；logical width 啟動時決定（`src/live/backend.cpp:509`、`src/live/backend.cpp:519`） | 建議 | 未測 4:3、直立、21:9、32:9、跨螢幕；需確認限制邊界，不宣稱無上限超寬。 |
| Windowed／Borderless／Alt+Enter／resize | Borderless 預設、window size 可自訂；v0.10.71 resize 重新繪製（`README.md:437`、`README.md:461`、`README.md:332`） | 有視窗模式、Alt+Enter、WM_SIZE／swapchain resize；視窗形狀改變時算圖比例與 HUD 版面即時跟著改（`src/live/backend.cpp:486`、`src/live/device.cpp:851`、`src/live/device.cpp:897`、`src/live/device.cpp:1429`、`src/live/device.cpp:1520`） | 可不做 | **作者更正（取代原推測）：** 新 core 依視窗自動比例，改變形狀不用重開；上游 v0.10.71 改變形狀仍要重開，新 core 做法更好，見 [HANDOFF.md](HANDOFF.md)。 |
| VSync／refresh／VRR | SFR_VSYNC（`src/launcher_settings.cpp:481`） | 有：CORE_VSYNC；插值另有 refresh／VRR 排程（`src/live/backend.cpp:490`、`src/live/device.cpp:1168`） | 必補 | 統一啟動器選項與插值模式的實際 Present 策略，避免 UI 說 off 卻有排程同步的混淆；未測撕裂／延遲。 |
| Sharp scaling | 最近鄰放大、超取樣仍平均縮小（`README.md:445`） | 沒有專用開關（推測）：present shader 使用 linearClamp（`src/live/device.cpp:1079`） | 必補 | 需要真正最近鄰呈現，不等同增加 Render Size。 |
| MSAA／AF／透明 AA／陰影／速度模糊 | 啟動器 export 表未提供專用 MSAA／AF 玩家設定（`src/launcher_settings.cpp:414`；功能限制未測） | 有：CORE_MSAA、ANISOTROPY、TRANSPARENCY_AA、SHADOW_SCALE、RADIAL_BLUR（`src/live/gfx_options.h:14`、`src/live/gfx_options.h:23`、`src/live/gfx_options.h:36`、`src/live/gfx_options.h:45`、`src/live/gfx_options.h:60`） | 建議 | 保留核心選項；MSAA 支援降級見我們 `README.md:55`，不要憑上游未設開關推論其 shader 完全沒有 AA。 |
| HUD edge／center、雙人、任務 counter | 超寬雙人、mission counter、Damage Survival gauge；v0.10.78 修 WGP 任務 3D 拉伸（`README.md:180`、`README.md:256`、`README.md:294`、`README.md:346`） | 部分／未測：有雙人 rule、WGP counter、race transform（`src/live/ui_layout.h:41`、`src/live/ui_layout.h:75`、`src/live/ui_layout.h:187`） | 必補 | counter 有規則不能證明任務 3D 視角已等價；驗收 v0.10.78 任務、倒數、Damage gauge、分割與結算。 |
| FPS 標題統計／遊戲內 FPS overlay | TITLE_STATS、FPS_OVERLAY、INSET（`src/launcher_settings.cpp:442`） | 部分：有 CORE_TITLE_STATS（`src/live/backend.cpp:499`）；未找到相同 FPS_OVERLAY 開關（推測；現有 overlay 是通用繪圖來源，`src/live/overlay.cpp:36`） | 建議 | 保留全螢幕也看得到的 FPS 開關；不要把標題列統計當成畫面內 overlay。 |

## 效能、高幀率與平台

| 功能 | 上游（出處 path:line） | 我們（有／部分／沒有／未測，出處 path:line） | 交付影響 | 備註 |
| --- | --- | --- | --- | --- |
| 主要高幀率路徑 | Test 可選 80／90／120／144 步進；文件明說插幀未實作，部分比較僅推算（`docs/high-frame-rate-races.md:299`、`docs/high-frame-rate-races.md:314`） | 有：預設 live_interp=on、logic 60；重播已錄 GPU work，不做 guest 讀寫（`src/live/backend.cpp:502`、`src/live/device.cpp:1175`） | 建議 | 依已定決策使用此路徑；未測各刷新率的實際呈現、HUD／粒子／骨架品質與輸入延遲，不承諾每次 refresh 必定成功出一張新圖。 |
| x2／x3 Test、單人、連線回 60 | 線上、webcam、Kinect 或關閉 frameskip 時不套用高步進（`src/test_options.h:264`、`docs/high-frame-rate-races.md:310`） | 部分：1～4 倍，要求 SCHED_COMPLETION；選賽前已知 network 會 x1，但倍率中 session 拋例外；本機多人仍可高倍率（`src/logic_rate.h:13`、`src/logic_rate.h:28`、`src/logic_rate.h:35`、`src/logic_rate.h:94`；`docs/LOGIC_RATE_X34.md:21`） | 必補 | 新 Test 只露 x2／x3；補單人 gate、在安全邊界退回 60 的連線生命週期，不以例外結束遊戲；180 Hz 也不是上游 144 Hz 的同值轉接。 |
| 高步進正確性 | 已修整數 timer、機關、skydive／minecart／water ski，但仍列真人／GP／Tag／雙人待辦（`README.md:312`、`README.md:318`、`README.md:322`、`README.md:328`；`docs/high-frame-rate-races.md:302`） | 部分／未測：x3／x4 報告明說未認證完整比賽；camera／AI／animation／HUD 尚有審核缺口（`docs/LOGIC_RATE_X34.md:6`、`docs/LOGIC_RATE_NEXT.md:289`） | 建議 | 不把倍率選項升為主要路徑；保留 Test 標示及限制，亦不要求逐項移植上游不同時鐘架構的 hook。 |
| 慢機 catch-up／固定步長 | 固定原版步長，略過繪圖追時間；避免跳台物理失常（`README.md:184`、`README.md:188`） | 有但模式不同：CORE_RACE_FRAMESKIP on／off、完整 guest 更新、落後太多重設時程（`src/live/race_skip.h:9`、`src/live/race_skip.h:15`） | 必補 | 上游 0／1／2（Off／Auto／Always）不能原樣塞給只接受 on／off 的 parser；Auto／Always 差異需明確處理或在新 runtime 隱藏不適用選項。 |
| Shader／PSO 準備與快取／發行包 | 隨附 shaders.pack、預備 pipeline（`README.md:82`、`README.md:120`；`src/launcher_platform_win32.cpp:157`） | 有獨立 shader-cache、manifest／psolib；shipped manifest、boot2 order（`src/live/raw_draw.cpp:58`、`src/live/raw_draw.cpp:427`、`src/live/pso_library.cpp:46`） | 必補 | 快取格式／translator 版本不同（`src/live/pso_manifest.cpp:64`），不可直接共用檔名冒充相容；DXC 已優先找執行檔旁 shader-tools，缺少才退回編譯期本機預設（`src/shaders/dxc.cpp:17`、`src/shaders/CMakeLists.txt:1`）；交付須驗證隨包 DLL 與必要資料齊全。 |
| 多執行緒／診斷選項 | PARALLEL_WORKER 固定 all、Test 可切 job／collision 等（`src/launcher_settings.cpp:435`、`src/test_options.h:234`） | 有自有 scheduler 與 CORE_SCHED_*（`src/host_scheduler.cpp:44`），未測與上游 Test 語意對等 | 可不做 | 不為對等複製每個實驗開關；不適用的 Test UI 應依 runtime 篩選，保留核心自己的問題回報工具。 |
| Windows x64／D3D12／SM6 | Win10／11，D3D12／Vulkan；D3D11 experimental（`README.md:350`） | 有 Windows 原生與 D3D12 FL11_0 建 device、SM6 shader（`src/settings.h:3`、`src/live/device.cpp:84`、`src/live/raw_draw.cpp:1527`） | 必補 | **FL11_0 不等於已通過 D3D12＋SM6 能力檢查**；補能力探測與明確選擇上游 D3D11。 |
| SSE4.2 無 AVX CPU | launcher 自選 SSE／AVX executable，含 OS AVX state 檢查（`src/game_program_choice.h:5`、`src/game_program_choice.h:20`、`src/launcher_platform_win32.cpp:130`） | 沒有 SSE 版本證據：全域 -march=sandybridge（`CMakeLists.txt:8`） | 必補 | 依決策交付 SSE4.2 build 並接回上游 CPU selector；不可把 GPU 退回與 CPU build 選擇混為同一判斷。 |
| 不支援 D3D12／SM6 的退回路徑 | 可選上游 D3D11；特定老 GPU 仍未實機測（`README.md:296`、`README.md:350`） | 沒有：renderer parser 僅 null／d3d12／warp（`src/live/backend.cpp:747`） | 必補 | 由啟動器路由到上游 runtime，保留正確 CPU build／設定／存檔；硬體不支援時不能只選 WARP 或直接退出。 |
| Linux／macOS／Android／iOS／Vulkan | 各平台需求與限制列於 `README.md:359`；macOS／iOS／Android 有各自 camera backend（`docs/camera-input.md:27`） | 沒有跨平台交付範圍：Windows API 與 build 指令（`src/settings.h:3`、`README.md:7`） | 可不做 | 按需求完整沿用上游程式碼及其已知限制；不移植本核心到其他平台，也不刪其 Test／觸控／tilt 設定。 |

## 啟動器與設定：逐項匯出契約

上游 Windows `start_game()` 以 UTF-16 設定環境並 CreateProcess（上游 `src/launcher_platform_win32.cpp:137`、`src/launcher_platform_win32.cpp:185`）。一般設定來自 `game_environment()`；Test 項目僅在選定且平台適用時附加（上游 `src/launcher_settings.cpp:559`）。空值代表移除變數（上游 `src/launcher_settings.h:258`）。以下表格含固定啟動預設、一般選項、手機條件項、shader 工具與所有 Test 變數；不是把每個變數都要求移植。

**共通讀取證據 N**：我們 `src/settings.h:42` 只查呼叫端明確指定的環境名稱，再讀同名語意的 ini key，沒有自動 SFR→CORE 轉換。已用 `rg` 掃描我們 `src/` 的全部 `SFR_` 字面名稱；表內「不讀／沒有（推測）」表示未命中相應讀取，功能缺少仍依各組實作佐證，未做執行驗證。以 N 引用的負面判斷都保留「推測」，不宣稱已排除所有動態組字可能。

| 功能 | 上游（出處 path:line） | 我們（有／部分／沒有／未測，出處 path:line） | 交付影響 | 備註 |
| --- | --- | --- | --- | --- |
| 命令列 image／assets／region | 兩個目錄後加 `--game-region=ntsc-us`（`src/launcher_settings.cpp:569`） | 部分：只識別 --render-backend，其餘都算 positional，超過兩個即拒絕（`src/main.cpp:143`） | 必補 | 未改啟動器就直接替換 executable，會在這裡拒絕啟動；接參數或在新 runtime 分支轉接，region 語意另對齊（目前 `src/guest_services.cpp:769` 回 0xff）。 |
| ini 檔位置與優先序 | launcher 設定包含畫面、存檔、輸入等（`src/launcher_settings.h:28`、`src/launcher_settings.h:201`、`src/launcher_settings.h:212`） | 部分：核心執行檔旁 settings.ini，env 優先（`src/settings.h:19`、`src/settings.h:42`） | 必補 | ini key 相同不代表 launcher 在別的目錄時仍讀得到；以明確轉接契約避免依賴碰巧共用資料夾。 |
| 啟動器 UI、ISO 安裝、語言／預設值、Mods／Achievements 頁、更新 | 沿用既有完整 launcher（`README.md:386`、`README.md:425`） | 沒有同等 GUI（推測）：只有核心 CLI／ini 入口（`src/main.cpp:143`、`src/settings.h:19`） | 可不做 | 留上游；必補是 runtime 路由、參數與設定契約，不是重做一個啟動器。 |
| `SFR_CALL_BUDGET` | 匯出或清除（`src/launcher_settings.cpp:421`） | 沒有（推測），N；無對應 CORE 玩家選項 | 可不做 | 上游診斷預設，不照搬其執行預算。 |
| `SFR_WATCHDOG_SECONDS` | 匯出或清除（`src/launcher_settings.cpp:422`） | 部分：不讀；CORE_STALL_SECONDS 只屬 metrics stall watchdog（`src/graphics_backend.cpp:52`） | 可不做 | 語意不同，不把一年秒數直接轉入核心。 |
| `SFR_ALLOW_RENDER_TARGETS` | 匯出或清除（`src/launcher_settings.cpp:423`） | 沒有直接讀取（推測），N | 可不做 | 核心使用自己的 D3D12 surface 路徑（`src/live/raw_draw.cpp:248`）。 |
| `SFR_TRACE_GRAPHICS` | 匯出或清除（`src/launcher_settings.cpp:424`） | 沒有直接讀取（推測），N | 可不做 | 固定關閉的上游診斷預設。 |
| `SFR_DIAGNOSTIC_ENTRIES` | 匯出或清除（`src/launcher_settings.cpp:425`） | 沒有直接讀取（推測），N | 可不做 | 固定關閉的上游診斷預設。 |
| `SFR_TRACE_IMPORTS` | 匯出或清除（`src/launcher_settings.cpp:426`） | 沒有直接讀取（推測），N | 可不做 | 核心另有編譯期 import metrics（`src/imports.cpp:673`）。 |
| `SFR_FRAME_LIMIT` | 匯出或清除（`src/launcher_settings.cpp:428`） | 部分：不讀；CORE_PACING_HZ（`src/graphics_backend.cpp:131`） | 必補 | 一般邏輯固定 60；顯示 refresh 由插值排程決定，不能一起限成 60 張。 |
| `SFR_RENDER_EVERY` | 匯出或清除（`src/launcher_settings.cpp:429`） | 沒有（推測），N；未找到相同每 N 格設定 | 建議 | 與 catch-up 自動跳格不同；若保留 launcher 選項須實作或標示不適用。 |
| `SFR_RACE_FRAMESKIP` | 匯出或清除（`src/launcher_settings.cpp:433`） | 部分：不讀；CORE_RACE_FRAMESKIP／ini race_frameskip（`src/live/backend.cpp:506`） | 必補 | SFR 0／1／2，CORE off／on；Always 沒有一對一模式（`src/live/race_skip.h:9`）。 |
| `SFR_TEST_RACE_SKIP_SLOW` | 匯出或清除（`src/launcher_settings.cpp:434`） | 沒有（推測），N | 可不做 | 上游刻意清除的舊實驗變數。 |
| `SFR_PARALLEL_WORKER` | 匯出或清除（`src/launcher_settings.cpp:439`） | 沒有直接讀取（推測），N；自有 scheduler（`src/host_scheduler.cpp:44`） | 可不做 | 上游固定 all；不回復已移除的單一 permit 選項。 |
| `SFR_VERTEX_CACHE` | 匯出或清除（`src/launcher_settings.cpp:440`） | 沒有直接讀取（推測），N | 可不做 | 上游 renderer 的效能開關；不代表核心完全沒有快取。 |
| `SFR_GPU_PIPELINE` | 匯出或清除（`src/launcher_settings.cpp:441`） | 沒有直接讀取（推測），N；自有 PSO library（`src/live/pso_library.cpp:46`） | 可不做 | 不是同語意的開關，勿直接改前綴。 |
| `SFR_TITLE_STATS` | 匯出或清除（`src/launcher_settings.cpp:442`） | 部分：不讀；CORE_TITLE_STATS／ini title_stats（`src/live/backend.cpp:499`） | 必補 | 已有功能，接回開關即可。 |
| `SFR_FPS_OVERLAY` | 匯出或清除（`src/launcher_settings.cpp:443`） | 沒有（推測），N；title_stats 只在標題列（`src/live/title_stats.h:37`） | 建議 | 一般 FPS 畫面內 overlay 另補。 |
| `SFR_ACHIEVEMENT_NOTIFICATIONS` | 匯出或清除（`src/launcher_settings.cpp:444`） | 部分：不讀；CORE_ACH_NOTIFICATIONS／ini achievement_notifications（`src/achievement_ui.cpp:44`） | 必補 | 通知顯示設定可轉接，成就資料格式另外處理。 |
| `SFR_FPS_OVERLAY_INSET` | 匯出或清除（`src/launcher_settings.cpp:445`） | 沒有（推測），N | 建議 | 隨 FPS overlay 補；標題列沒有 inset 的等價項。 |
| `SFR_AUDIO` | 匯出或清除（`src/launcher_settings.cpp:446`） | 部分：不讀；CORE_AUDIO（`src/guest_audio.cpp:182`） | 必補 | 只接受 0／1（`src/audio_output.h:35`）。 |
| `SFR_PROFILE` | 匯出或清除（`src/launcher_settings.cpp:448`） | 部分：不讀；CORE_PROFILE／ini profile（`src/local_profile.cpp:16`） | 必補 | 上游固定 1；核心預設 0，漏轉接就沒有持久化玩家。 |
| `SFR_GAME_LANGUAGE` | 匯出或清除（`src/launcher_settings.cpp:449`） | 沒有遊戲語言選擇（`src/local_profile.h:15`、`src/guest_services.cpp:786`） | 必補 | CORE_UI_LANGUAGE／CORE_ACH_LANGUAGE 不是等價項。 |
| `SFR_VOICE_LANGUAGE` | 匯出或清除（`src/launcher_settings.cpp:450`） | 沒有（推測），N；資產查找見 `src/guest_files.cpp:145` | 必補 | 需配音檔轉址，不是調音量。 |
| `SFR_VOLUME` | 匯出或清除（`src/launcher_settings.cpp:451`） | 部分：不讀；CORE_AUDIO_VOLUME（`src/guest_audio.cpp:182`） | 必補 | 百分比 0～100（`src/audio_output.h:42`）；未找到 ini volume 對接（推測）。 |
| `SFR_SKIP_MOVIES` | 匯出或清除（`src/launcher_settings.cpp:452`） | 沒有同等開關（推測），N；CORE_MOVIE_FINISHED 是 EOF bypass（`README.md:73`） | 必補 | 自動略過與長按略過、診斷 EOF 不同。 |
| `SFR_SKIP_LOGOS` | 匯出或清除（`src/launcher_settings.cpp:453`） | 沒有同等開關（推測），N | 必補 | 與 skip_movies 分開保留。 |
| `SFR_SUPER_SONIC_STAY_ON_BOARD` | 匯出或清除（`src/launcher_settings.cpp:454`） | 沒有（推測），N；只有一般 patch helper（`src/patches/game_patches.cpp:6`） | 必補 | 包含離線限制與連線停用。 |
| `SFR_SUPER_SONIC_ALL_TYPES` | 匯出或清除（`src/launcher_settings.cpp:455`） | 沒有（推測），N；只有一般 patch helper（`src/patches/game_patches.cpp:6`） | 必補 | 須與 stay-on-board 及磨軌修正一起移植。 |
| `SFR_CPU_DIFFICULTY` | 匯出或清除（`src/launcher_settings.cpp:456`） | 沒有（推測），N | 必補 | 僅離線 Free Race 的四級選項。 |
| `SFR_PLAIN_RACE_LOADING` | 匯出或清除（`src/launcher_settings.cpp:457`） | 沒有（推測），N；boot 準備畫面不是此功能（`src/live/device.cpp:496`） | 必補 | 不能用 CORE_LIVE_BOOT_SCREEN 代替。 |
| `SFR_WINDOW_WIDTH` | 匯出或清除（`src/launcher_settings.cpp:458`） | 部分：不讀；CORE_WINDOW_SIZE／ini window_size（`src/live/backend.cpp:512`） | 必補 | 把 width 與 height 合成 WxH；ini 沒有獨立 window_width 讀取。 |
| `SFR_WINDOW_HEIGHT` | 匯出或清除（`src/launcher_settings.cpp:459`） | 部分：不讀；CORE_WINDOW_SIZE／ini window_size（`src/live/backend.cpp:512`） | 必補 | 同上一列；尊重 Windowed／Borderless 的有效尺寸。 |
| `SFR_RENDER_SCALE` | 匯出或清除（`src/launcher_settings.cpp:462`） | 部分：不讀；CORE_RESOLUTION_SCALE／ini resolution_scale（`src/live/backend.cpp:471`） | 必補 | 上游此值是轉算後的 720 lines 百分比；優先從 Render Size 原值轉接。CORE_RENDER_SCALE 是整數軸，不能直接代入。 |
| `SFR_RENDER_SIZE` | 匯出或清除（`src/launcher_settings.cpp:464`） | 部分：不讀；CORE_RESOLUTION_SCALE／ini resolution_scale（`src/live/backend.cpp:471`） | 必補 | Original=0 或 25～300 每 25%；核心固定 startup scale 的 resize 差異另驗。 |
| `SFR_ASPECT_MODE` | 匯出或清除（`src/launcher_settings.cpp:471`） | 部分：不讀；CORE_ASPECT_RATIO／ini aspect_ratio（`src/live/backend.cpp:519`） | 必補 | original→16:9，auto→auto。 |
| `SFR_ASPECT_RATIO` | 匯出或清除（`src/launcher_settings.cpp:473`） | 部分：不讀；CORE_ASPECT_OVERRIDE／ini aspect_override（`src/live/backend.cpp:522`） | 建議 | 上游 launcher 正常會清空此固定比例；不要誤接 CORE_ASPECT_RATIO 的模式字串。 |
| `SFR_UI_ALIGN` | 匯出或清除（`src/launcher_settings.cpp:475`） | 部分：不讀；CORE_UI_ALIGN／ini ui_align（`src/live/backend.cpp:525`） | 必補 | edge／center。 |
| `SFR_FULLSCREEN` | 匯出或清除（`src/launcher_settings.cpp:477`） | 部分：不讀；CORE_WINDOW_MODE 或 ini fullscreen（`src/live/backend.cpp:486`） | 必補 | 1→borderless，0→windowed；parser 亦接受 1／0。 |
| `SFR_VSYNC` | 匯出或清除（`src/launcher_settings.cpp:481`） | 部分：不讀；CORE_VSYNC／ini vsync（`src/live/backend.cpp:490`） | 必補 | 補插值排程與 VSync UI 的行為說明及實測。 |
| `SFR_PRESENT_FILTER` | 匯出或清除（`src/launcher_settings.cpp:482`） | 沒有專用開關（推測），N；present 使用 linearClamp（`src/live/device.cpp:1079`） | 必補 | 補 nearest／linear；不要以 MSAA 或 render scale 代替。 |
| `SFR_GRAPHICS` | 匯出或清除（`src/launcher_settings.cpp:484`） | 部分：不讀；CORE_RENDER_BACKEND／--render-backend（`src/live/backend.cpp:747`） | 必補 | D3D12→新核心；D3D11 走上游 executable；Vulkan 亦留上游，不能傳給只認三個 backend 的核心。 |
| `SFR_CAMERA` | 匯出或清除（`src/launcher_settings.cpp:495`） | 有：CORE_CAMERA 優先，否則直接讀 SFR_CAMERA；只認 kinect（`src/nui_kinect.cpp:43`） | 必補 | kinect 已接；motion／webcam 路徑缺少（推測），不能把 off／motion 都當 Kinect。 |
| `SFR_KINECT_MODEL` | 匯出或清除（`src/launcher_settings.cpp:496`） | 有：直接讀（`src/kinect/kinect_sensor.cpp:53`） | 可不做 | 沿用 1／2 選擇，硬體仍未測。 |
| `SFR_KINECT_V2_DEPTH_VIEW` | 匯出或清除（`src/launcher_settings.cpp:500`） | 有：直接讀（`src/kinect/kinect_v2_depth.cpp:189`） | 可不做 | ideal／fit／sensor。 |
| `SFR_KINECT_V2_DEPTH_DISTANCE` | 匯出或清除（`src/launcher_settings.cpp:501`） | 有：直接讀（`src/kinect/kinect_v2_depth.cpp:189`） | 可不做 | 沿用校準值，勿改成不同單位。 |
| `SFR_KINECT_V2_DEPTH_HEIGHT` | 匯出或清除（`src/launcher_settings.cpp:502`） | 有：直接讀（`src/kinect/kinect_v2_depth.cpp:190`） | 可不做 | 沿用深度視圖高度。 |
| `SFR_KINECT_V2_DEPTH_FOLLOW` | 匯出或清除（`src/launcher_settings.cpp:503`） | 有：直接讀（`src/kinect/kinect_v2_depth.cpp:191`） | 可不做 | 沿用跟隨秒數。 |
| `SFR_KINECT_V2_DEPTH_DEADBAND` | 匯出或清除（`src/launcher_settings.cpp:504`） | 有：直接讀（`src/kinect/kinect_v2_depth.cpp:191`） | 可不做 | 沿用公尺 deadband。 |
| `SFR_KINECT_V2_SKELETON_DISTANCE` | 匯出或清除（`src/launcher_settings.cpp:506`） | 有：直接讀（`src/kinect/kinect_v2_depth.cpp:192`） | 可不做 | launcher 刻意清空舊 override，應保持該行為。 |
| `SFR_CAMERA_DEVICE` | 匯出或清除（`src/launcher_settings.cpp:507`） | 沒有（推測），N | 必補 | 隨 webcam 補裝置選擇。 |
| `SFR_CAMERA_MIRROR` | 匯出或清除（`src/launcher_settings.cpp:508`） | 沒有（推測），N | 必補 | 隨 webcam 補鏡像，避免左右相反。 |
| `SFR_MENU_HAND_STEADY` | 匯出或清除（`src/launcher_settings.cpp:509`） | 部分：不讀；CORE_KINECT_SMOOTHING／FILTER 是另一算法（`src/nui_hooks.cpp:872`、`src/nui_hooks.cpp:916`） | 建議 | 不是毫米穩定圈的等價項，不能只改變數名稱。 |
| `SFR_MENU_STEADY_RADIUS` | 匯出或清除（`src/launcher_settings.cpp:510`） | 部分：不讀；無相同毫米半徑（推測），N；現有平滑見 `src/nui_hooks.cpp:898` | 建議 | 保留上游 deadband 或在新 runtime 說明差異。 |
| `SFR_VOICE` | 匯出或清除（`src/launcher_settings.cpp:511`） | 沒有（推測），N | 必補 | 補主機麥克風辨識；手把發出選單命令不等價。 |
| `SFR_HIDE_KINECT_UI` | 匯出或清除（`src/launcher_settings.cpp:514`） | 沒有（推測），N；CORE_HUD_TOGGLE 不同（`src/nui_hooks.cpp:85`） | 必補 | player／1／空字串語意含是否保留麥克風列。 |
| `SFR_BUTTON_PROMPTS` | 匯出或清除（`src/launcher_settings.cpp:516`） | 沒有（推測），N | 必補 | 一般遊戲姿勢提示，不是 Photo Mode 的提示列。 |
| `SFR_CAMERA_RACE_TRACE` | 匯出或清除（`src/launcher_settings.cpp:517`） | 沒有（推測），N | 建議 | 保留上游體感問題回報能力；已有 sensor log 不是同一 trace。 |
| `SFR_AVATAR` | 匯出或清除（`src/launcher_settings.cpp:518`） | 不讀；initialize 固定失敗（`src/avatar_imports.inc:3`） | 可不做 | 上游已把這個變數當無效舊值；應修 Avatar 本身，不復活舊的禁用行為。 |
| `SFR_AVATAR_MODEL` | 匯出或清除（`src/launcher_settings.cpp:519`） | 沒有（推測），N；現有只是空 assets（`src/avatar_imports.inc:7`） | 必補 | 接回 VRM／GLB renderer 與生命週期。 |
| `SFR_AVATAR_BODY` | 匯出或清除（`src/launcher_settings.cpp:522`） | 沒有：body 固定 1（`src/avatar_imports.inc:6`） | 必補 | 讀取 1／2 並保留上游模型男女設定。 |
| `SFR_MODS_INI` | 匯出或清除（`src/launcher_settings.cpp:524`） | 沒有（推測），N；直接查 game root（`src/guest_files.cpp:145`） | 必補 | 讀 cpkredir／ModsDB 與順序，保留新增檔案與 Unicode 路徑。 |
| `SFR_CAMERA_DEBUG` | 匯出或清除（`src/launcher_settings.cpp:526`） | 沒有（推測），N | 建議 | webcam skeleton debug，不等於 Kinect preview。 |
| `SFR_PLAYER1_INPUT` | 匯出或清除（`src/launcher_settings.cpp:532`） | 部分：不讀；固定合併 pad＋鍵盤（`src/input_script.cpp:180`、`src/input_script.cpp:196`） | 必補 | 須保留 both／gamepad／keyboard 選擇。 |
| `SFR_PLAYER2_INPUT` | 匯出或清除（`src/launcher_settings.cpp:533`） | 部分：不讀；CORE_SECOND_PAD 只控制第二支 XInput（`src/input_script.cpp:168`） | 必補 | 缺 keyboard／指定來源路徑（推測）。 |
| `SFR_PLAYER1_GAMEPAD` | 匯出或清除（`src/launcher_settings.cpp:534`） | 部分：不讀；固定 XInput port 0（`src/input_script.cpp:183`） | 必補 | 裝置名稱不能直接當 port。 |
| `SFR_PLAYER2_GAMEPAD` | 匯出或清除（`src/launcher_settings.cpp:535`） | 部分：不讀；固定 XInput port 1（`src/input_script.cpp:155`） | 必補 | 保留插拔身分與選擇。 |
| `SFR_PLAYER1_KEYS` | 匯出或清除（`src/launcher_settings.cpp:536`） | 有：直接讀；ini player1_keys（`src/input_bindings.cpp:156`） | 可不做 | env 優先；仍需 CORE_INPUT_LIVE=1（`src/input_script.cpp:258`）。 |
| `SFR_PLAYER1_PAD` | 匯出或清除（`src/launcher_settings.cpp:537`） | 沒有（推測），N；按鍵直接取 XInput（`src/input_script.cpp:184`） | 必補 | 補手把重綁。 |
| `SFR_PLAYER2_KEYS` | 匯出或清除（`src/launcher_settings.cpp:538`） | 沒有（推測），N | 必補 | 補 2P 鍵盤及不與 1P 混線的 routing。 |
| `SFR_PLAYER2_PAD` | 匯出或清除（`src/launcher_settings.cpp:539`） | 沒有（推測），N；第二支直接取 XInput（`src/input_script.cpp:157`） | 必補 | 補 2P 手把重綁。 |
| `SFR_LIVE_HOST` | 匯出或清除（`src/launcher_settings.cpp:541`） | 沒有（推測），N；離線登入見 `src/guest_services.cpp:732` | 必補 | 須包含 in-process server 與協定，不是只讀 flag。 |
| `SFR_LIVE_SERVER` | 匯出或清除（`src/launcher_settings.cpp:542`） | 沒有（推測），N；session 訊息不支援（`src/guest_services.cpp:832`） | 必補 | 接回 client、虛擬 socket 與通知。 |
| `SFR_LIVE_NAME` | 匯出或清除（`src/launcher_settings.cpp:543`） | 沒有（推測），N；只有 local profile name（`src/local_profile.cpp:16`） | 必補 | 線上顯示名不得改變離線 owner。 |
| `SFR_LIVE_PASSWORD` | 匯出或清除（`src/launcher_settings.cpp:546`） | 沒有（推測），N | 必補 | 沿用上游 PASS／token／失敗處理，不能把密碼寫到 log。 |
| `SFR_TOUCH_CONTROLS` | 匯出或清除（`src/launcher_settings.cpp:548`） | 沒有（推測），N | 可不做 | 本項 exporter 限手機；手機沿用上游。Windows 觸控實作另列必補。 |
| `SFR_TOUCH_LABELS` | 匯出或清除（`src/launcher_settings.cpp:549`） | 沒有（推測），N | 可不做 | 手機條件匯出，留上游；不是 Windows 觸控可刪的理由。 |
| `SFR_TOUCH_HIDDEN` | 匯出或清除（`src/launcher_settings.cpp:551`） | 沒有（推測），N | 可不做 | 手機觸控自訂留上游。 |
| `SFR_TOUCH_UNNAMED` | 匯出或清除（`src/launcher_settings.cpp:552`） | 沒有（推測），N | 可不做 | 手機觸控自訂留上游。 |
| `SFR_TOUCH_LAYOUT` | 匯出或清除（`src/launcher_settings.cpp:554`） | 沒有（推測），N | 可不做 | 手機觸控排版編輯留上游。 |
| `SFR_TILT` | 匯出或清除（`src/launcher_settings.cpp:555`） | 沒有（推測），N | 可不做 | 手機轉向留上游。 |
| `SFR_TILT_LEAN` | 匯出或清除（`src/launcher_settings.cpp:556`） | 沒有（推測），N | 可不做 | 手機 tilt-to-kick，舊 key 名仍沿用；留上游。 |
| `SFR_SHADER_TRANSLATOR` | 匯出或清除（`src/launcher_settings.cpp:638`） | 沒有直接讀取（推測），N；自有 translator／shader library（`src/live/pso_manifest.cpp:64`） | 可不做 | 保留上游 runtime 工具路徑；核心使用自己隨包工具，不強接不相容 translator。 |
| `SFR_SHADER_COMMON` | 匯出或清除（`src/launcher_settings.cpp:639`） | 沒有直接讀取（推測），N | 可不做 | shader ABI／translator 版本以各 runtime 分開管理。 |
| `SFR_DXC` | 匯出或清除（`src/launcher_settings.cpp:640`） | 沒有直接讀取（推測），N；核心優先找隨包 shader-tools，再用編譯期預設（`src/shaders/dxc.cpp:17`） | 可不做 | 整體可攜包裝仍屬必補，毋須硬接同名工具參數。 |
| `SFR_DXC_SPIRV` | 匯出或清除（`src/launcher_settings.cpp:641`） | 沒有直接讀取（推測），N | 可不做 | SPIR-V 留上游 Vulkan。 |
| `SFR_DXC_LIBRARY` | 匯出或清除（`src/launcher_settings.cpp:642`） | 沒有直接讀取（推測），N；核心 DXC 路徑見 `src/shaders/dxc.cpp:17` | 可不做 | 已支援隨包 DLL；驗證該檔存在，避免落到開發機 fallback。 |
| `SFR_RUNTIME_SHADER_CACHE` | 匯出或清除（`src/launcher_settings.cpp:643`） | 部分：不讀；CORE_SHADER_CACHE（`src/live/raw_draw.cpp:58`） | 必補 | CORE 是 cache 檔案，上游傳目錄；不可直接字串對接或覆寫上游 cache。 |
| `SFR_SAVE_DIRECTORY` | 匯出或清除（`src/launcher_platform_win32.cpp:152`） | 部分：不讀；CORE_SAVE_DIRECTORY／ini save_directory（`src/local_profile.cpp:23`） | 必補 | 上游先解析成相對 launcher 的實際路徑；轉入該路徑，維持資料位置。 |
| `SFR_SHADER_PACK` | 匯出或清除（`src/launcher_platform_win32.cpp:157`） | 部分：不讀；自有 shader library／CORE_SHADER_CACHE（`src/live/raw_draw.cpp:58`） | 必補 | 未測上游 pack 能否作為輸入；不可假設 cache／shader ABI 相同。 |

### Test 頁的全部 SFR 變數

下列預設皆為「沒有直接讀取（推測），N」，不表示核心沒有相同最佳化；不同 renderer／scheduler 的 Test 開關不可視為可互換 API。可不做＝保留在上游 runtime，對新核心篩掉不適用項；不要求為對等重做每個上游實驗。

| 功能 | 上游（出處 path:line） | 我們（有／部分／沒有／未測，出處 path:line） | 交付影響 | 備註 |
| --- | --- | --- | --- | --- |
| `SFR_TEST_DISPATCH_LOOP`（改寫著色器分派迴圈） | `src/test_options.h:85` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 此為上游實驗控制；新核心隱藏不適用選項。 |
| `SFR_TEST_DEPTH_CLIP`（裁切深度） | `src/test_options.h:93` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 此為上游實驗控制；新核心隱藏不適用選項。 |
| `SFR_TEST_NO_DESCRIPTOR_INDEXING`（小型材質組） | `src/test_options.h:101` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 此為上游實驗控制；新核心隱藏不適用選項。 |
| `SFR_TEST_NO_CLIP_DISTANCE`（著色器不使用 clip distance） | `src/test_options.h:107` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 此為上游實驗控制；新核心隱藏不適用選項。 |
| `SFR_TEST_DEPTH_D24S8`（24 位元深度緩衝） | `src/test_options.h:112` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 此為上游實驗控制；新核心隱藏不適用選項。 |
| `SFR_TEST_NO_DEVICE_ADDRESS`（不使用 buffer device address） | `src/test_options.h:117` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 此為上游實驗控制；新核心隱藏不適用選項。 |
| `SFR_TEST_NO_INVERTED_DEPTH`（以著色器翻轉深度） | `src/test_options.h:123` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 核心另有 D3D12 options13 能力判斷（`src/live/raw_draw.cpp:853`），未測與上游強制選項等價。 |
| `SFR_RENDER_THREAD`（渲染執行緒） | `src/test_options.h:129` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 不直接映射 renderer 執行緒實作，避免引入不適用切換。 |
| `SFR_INDEX_CACHE`（索引快取） | `src/test_options.h:135` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 此為上游實驗控制；新核心隱藏不適用選項。 |
| `SFR_STREAM_CACHE`（保留整段頂點資料） | `src/test_options.h:140` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 此為上游實驗控制；新核心隱藏不適用選項。 |
| `SFR_CONSTANT_RUNS`（只上傳用到的常數） | `src/test_options.h:147` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 此為上游實驗控制；新核心隱藏不適用選項。 |
| `SFR_CONSTANT_UPLOAD_REUSE`（重複使用著色器常數） | `src/test_options.h:152` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 此為上游實驗控制；新核心隱藏不適用選項。 |
| `SFR_CLEAR_LOAD_OPS`（在繪製階段開始時清除） | `src/test_options.h:157` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 此為上游實驗控制；新核心隱藏不適用選項。 |
| `SFR_DEFER_CLEARS`（畫面要畫時才清除） | `src/test_options.h:165` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 此為上游實驗控制；新核心隱藏不適用選項。 |
| `SFR_TEXTURE_MIPS`（貼圖的 mip 層級） | `src/test_options.h:173` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 建議 | 測 mip 的實際載入與遠景品質；未直接讀此開關不等於沒有 mip。上游功能見 `README.md:290`。 |
| `SFR_TEXTURE_ASTC`（ASTC 貼圖） | `src/test_options.h:181` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | Android 專用，完整留上游。 |
| `SFR_RESOLVE_SWAP`（清除時換一張畫面） | `src/test_options.h:189` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 此為上游實驗控制；新核心隱藏不適用選項。 |
| `SFR_TEXTURE_SAME_CHECK`（保留沒變的貼圖） | `src/test_options.h:197` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 此為上游實驗控制；新核心隱藏不適用選項。 |
| `SFR_TEST_X11`（使用 X11） | `src/test_options.h:205` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | Linux 專用，完整留上游。 |
| `SFR_CORE_PLAN`（核心配置） | `src/test_options.h:214` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | Android 專用，完整留上游。 |
| `SFR_PERF_HINT`（效能提示） | `src/test_options.h:220` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | Android 專用，完整留上游。 |
| `SFR_AUDIO_PRIORITY`（音效執行緒優先） | `src/test_options.h:228` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | Android 專用；CORE_SCHED_PRIORITIES 不是已證明等價的音效控制（`src/host_scheduler.cpp:45`）。 |
| `SFR_MAIN_HELPS_JOBS`（主執行緒執行比賽工作） | `src/test_options.h:234` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 核心採自己的 scheduler（`src/host_scheduler.cpp:44`）；不承諾相同工作協助開關。 |
| `SFR_MAIN_HELPS_COLLISION`（主執行緒執行碰撞工作） | `src/test_options.h:240` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 核心採自己的 completion／scheduler（`src/host_scheduler.cpp:44`）；未測等價。 |
| `SFR_MAIN_AFFINITY`（固定主執行緒） | `src/test_options.h:246` | 部分：不讀；CORE_SCHED_SOFT_AFFINITY（`src/host_scheduler.cpp:45`），未證明語意等價 | 可不做 | soft affinity 與固定主執行緒不直接互換。 |
| `SFR_HOST_TIMING`（不受電源節流影響） | `src/test_options.h:252` | 部分：不讀；CORE_SCHED_TIMER_1MS（`src/host_scheduler.cpp:46`），未證明語意等價 | 可不做 | 1 ms timer 不代表同時完成 Windows 電源節流處理。 |
| `SFR_STEP_WAITS_COLLISION`（比賽步進等待碰撞檢查） | `src/test_options.h:259` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 建議 | 保留原有碰撞 completion 正確性；不要求開放會停用修正的舊 Test。核心倍率依賴 completion（`src/logic_rate.h:28`）。 |
| `SFR_RACE_STEP_RATE`（比賽步進頻率） | `src/test_options.h:264` | 部分：不讀；CORE_LOGIC_RATE=1／2／3／4（`src/logic_rate.h:13`） | 必補 | 依決策只露單人 x2／x3；主路徑為 CORE_LIVE_INTERP，不是此倍率；網路退回及單人 gate 尚缺。 |
| `SFR_UNDRAWN_STAGE_AREAS`（跳過的畫格：賽道只找區域） | `src/test_options.h:272` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 核心 catch-up 明定完整 guest 更新（`src/live/race_skip.h:15`）；不接回可能破壞跳台的舊實驗。 |
| `SFR_TOUCH_IN_SCENES`（過場畫面顯示觸控按鈕） | `src/test_options.h:280` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | Android／iOS 專用 Test，留上游。 |
| `SFR_FRAME_METRICS`（畫格時間） | `src/test_options.h:287` | 部分：不讀；CORE_FRAME_LOG（`src/live/backend.cpp:726`、`src/graphics_backend.cpp:272`），輸出契約未測 | 可不做 | 可以保留核心自己的記錄；不要承諾上游 log parser 可直接使用。 |
| `SFR_GPU_TIMING`（GPU 時間） | `src/test_options.h:292` | 部分：不讀；核心已有 GPU 時間統計（`src/live/title_stats.h:20`），無同等 Test 開關證據 | 可不做 | 畫面統計與上游詳細 GPU log 不等價。 |
| `SFR_AUDIO_CUES`（音效 cue ID） | `src/test_options.h:297` | 沒有直接讀取（推測），N（`src/settings.h:42`）；未建立等價 CORE 開關 | 可不做 | 沒有同等 cue trace 證據（推測）；可先保留核心診斷方式。 |
| `SFR_DRAW_CAPTURE`（逐次擷取比賽畫格的繪製） | `src/test_options.h:302` | 部分：不讀；CORE_LIVE_TAP（`src/live/backend.cpp:455`），不是同等逐 draw 圖片 | 可不做 | 不硬接；若上游 bug report 依賴 draw-capture，需另訂轉換或提供核心重播工具。 |

### 不經一般設定匯出、但會影響整合的項目

| 功能 | 上游（出處 path:line） | 我們（有／部分／沒有／未測，出處 path:line） | 交付影響 | 備註 |
| --- | --- | --- | --- | --- |
| SFR_PROFILE_NAME（runtime 可讀，launcher 一般表未設定） | `src/local_profile.cpp:17`、`docs/saves.md:12` | 部分：CORE_PROFILE_NAME／ini profile_name（`src/local_profile.cpp:16`） | 必補 | 繼承使用者既有 profile name；空字串／15 bytes 截斷與 XUID 計算須一起核對。 |
| SFR_TWO_PLAYER_WIDE（runtime override） | `README.md:478` | 未測：有雙人 layout rule，但未找到此 SFR 讀取（推測，`src/live/ui_layout.h:41`） | 建議 | 若對新核心仍保留 override，應有明確等價行為；不是一般 launcher 每次設定的變數。 |
| 啟動器自己的除錯／自動化環境 | 例如 SFR_LAUNCHER_INPUT_SCRIPT、SCREENSHOT、AUTOPLAY（`src/launcher_main.cpp:1471`、`src/launcher_main.cpp:5287`、`src/launcher_main.cpp:5299`） | 可沿用上游 launcher；核心不需實作（`src/main.cpp:143`） | 可不做 | 不把 launcher 自用測試開關列為遊戲功能缺口；亦不把 CMake 的 SFR_* 巨集當執行環境設定。 |

### 示範包與正式啟動器的差異

所有本節腳本引用皆為 `../dist/SFR-Core-intb1-20261108/play_tp.ps1`（相對我們 repo），**只讀未執行**。

| 功能 | 上游（出處 path:line） | 我們（有／部分／沒有／未測，出處 path:line） | 交付影響 | 備註 |
| --- | --- | --- | --- | --- |
| 可見視窗與真人輸入預設 | launcher 啟動會傳設定與兩個資料目錄（`src/launcher_settings.cpp:414`、`src/launcher_settings.cpp:569`） | 部分：腳本明設 D3D12、INPUT_LIVE=1、PACING_HZ=60、INTERP；核心裸啟動預設 null、非真人輸入（`../dist/SFR-Core-intb1-20261108/play_tp.ps1:15`；`src/live/backend.cpp:747`、`src/input_script.cpp:258`） | 必補 | 正式 launcher 路由需提供這些必要預設，不能只更換執行檔名稱。 |
| 存檔、畫質、平滑的示範預設 | 上游 profile 固定 1、Render Size 由選項匯出（`src/launcher_settings.cpp:448`、`src/launcher_settings.cpp:469`） | 有腳本設定：profile=1、radial blur=0、MSAA 預設 4、AF=0、各平滑預設 20（`../dist/SFR-Core-intb1-20261108/play_tp.ps1:9`、`../dist/SFR-Core-intb1-20261108/play_tp.ps1:16`、`../dist/SFR-Core-intb1-20261108/play_tp.ps1:22`） | 建議 | 這是包裝預設，不是核心所有呼叫情況的預設；正式 UI 應明示或持久化。 |
| Kinect 示範預設 | launcher 有獨立 v1／v2 與深度調整（`src/launcher_settings.cpp:495`） | 部分：Camera 有值就另外固定 SFR_KINECT_MODEL=2 與 ideal 調整（`../dist/SFR-Core-intb1-20261108/play_tp.ps1:23`） | 必補 | 不能原封拿來代替 launcher 的 v1／v2 選擇；需要保留使用者已校準的值。 |
| 環境清理、ini 與記錄 | launcher 逐項設定／移除 SFR，UTF-16 傳值（`src/launcher_platform_win32.cpp:142`） | 部分：腳本先清全部 CORE_*，不清全部 SFR；Log on 才重導 stderr（`../dist/SFR-Core-intb1-20261108/play_tp.ps1:14`、`../dist/SFR-Core-intb1-20261108/play_tp.ps1:31`） | 必補 | 不能把此示範腳本當設定相容層；正式方案應定義殘留 CORE／SFR／ini 的優先序並保留問題回報 log。Unicode 目錄與名稱尚未測。 |

## 交付優先順序

### 交付前必補

1. **啟動與設定契約**：補第三個 region 參數、選擇新 runtime、真人輸入／D3D12／profile 預設、SFR→CORE 的型別及值轉換，含 ini 位置／優先序。以逐項表的「必補」為準；尤其是 Render Size、frameskip、aspect 模式／固定比例、window dimensions，不能只替換前綴（上游 `src/launcher_settings.cpp:569`；我們 `src/main.cpp:143`、`src/live/backend.cpp:471`、`src/live/race_skip.h:9`）。
2. **連線完整鏈與倍率安全限制**：接回上游 session／client／service／虛擬網路／身分／通知；單人 x2／x3 Test、連線 60，處理選賽前及賽事中生命週期。現況的 network 例外不符合回退需求，本機多人也尚未排除（上游 `docs/xbox-live.md:115`、`docs/high-frame-rate-races.md:310`；我們 `src/guest_services.cpp:832`、`src/logic_rate.h:35`、`docs/LOGIC_RATE_X34.md:21`）。
3. **玩家資料無損互通**：沿用 profile 名稱／XUID／save root；驗證上游↔核心存檔回讀；解決 achievements.txt／json 的雙向相容及啟動器讀取，保留首次解鎖時間（上游 `docs/saves.md:12`、`docs/saves.md:43`；我們 `src/local_profile.cpp:7`、`src/achievements.cpp:190`）。
4. **Avatar 與 mods／語言**：修 Avatar initialize／無模型路徑，接回自訂模型、男女 body、動畫與 D3D12 繪製；補 ModsDB／cpkredir 優先序、遊戲／配音語言及大型語音包所需行為（上游 `docs/avatar.md:37`、`docs/mods.md:49`、`docs/system-language.md:45`；我們 `src/avatar_imports.inc:3`、`src/guest_files.cpp:145`、`src/local_profile.h:15`）。
5. **Windows 輸入不能退步**：PS HID／XInput 指定裝置與震動、雙人各自鍵盤／手把綁定、Windows 觸控、webcam 與麥克風語音；完成雙人 Gear／Tag／Relay／插拔驗證（上游 `docs/two-players.md:14`、`docs/two-players.md:29`、`README.md:204`、`src/launcher_settings.h:165`；我們 `src/input_script.cpp:153`、`src/guest_services.cpp:762`、`src/nui_kinect.cpp:43`、`src/live/device.cpp:824`）。
6. **上游已提供的玩家選項**：電影／logo 自動略過與長按保護、CPU 難度、Super Sonic 兩項與離線限制、plain race loading、Kinect UI 隱藏／一般按鍵提示、Sharp scaling。缺項詳見遊戲功能／設定表；不要求重做已有的 Photo Mode（上游 `src/launcher_settings.cpp:452`、`src/launcher_settings.cpp:511`、`README.md:445`；我們 `src/nui_hooks.cpp:334`、`src/live/device.cpp:1079`）。
7. **硬體分流與可攜包裝**：SSE4.2 核心 build、接回 CPU selector、D3D12／SM6 探測，不支援時啟動上游 D3D11；打包正確 DXC／shader／PSO 資料並隔離快取。不能依賴開發機路徑或 WARP 充當退回（上游 `src/game_program_choice.h:5`、`README.md:350`；我們 `CMakeLists.txt:8`、`src/shaders/CMakeLists.txt:1`、`src/live/backend.cpp:747`）。
8. **畫面回歸驗收**：resize／Alt+Enter 後 render size 與形狀、VSync／插值排程、v0.10.78 超寬 WGP 任務 3D／倒數／counter、Damage gauge、雙人 HUD／結算。這是「未測必驗」，不是已證明全部壞掉（上游 `README.md:332`、`README.md:346`；我們 `src/live/backend.cpp:509`、`src/live/ui_layout.h:75`、`src/live/device.cpp:1429`）。

### 建議

- 針對 60 Hz＋refresh 插值做固定刷新率／VRR、動畫骨架／粒子／HUD、輸入延遲與 GPU 負載驗收；x2／x3 完整比賽與機關另測，維持 Test 身分（上游 `docs/high-frame-rate-races.md:302`；我們 `src/live/device.cpp:1168`、`docs/LOGIC_RATE_NEXT.md:289`）。
- 保留感測器校準；分清上游毫米穩定圈與核心 easing／filter，不擅改硬體輸入行為；驗證 v1／v2、失去追蹤／恢復與調整視窗（上游 `src/launcher_settings.h:144`；我們 `src/nui_hooks.cpp:872`、`src/nui_kinect.cpp:66`）。
- 保留全螢幕 FPS overlay、可辨識核心版本的 log／About，以及和上游 issue 回報所需的診斷出口；對新 runtime 隱藏不適用的 Test，不宣稱同語意（上游 `src/launcher_settings.cpp:442`、`src/test_options.h:287`；我們 `src/live/title_stats.h:37`、`src/live/backend.cpp:455`）。
- 依交接功能清單驗收 Photo Mode、截圖與 MSAA／AF 等額外功能，不為本次對等新增更多模式（我們 `docs/HANDOFF.md`）。

### 留給上游／可不做

- 完整 launcher 的安裝、ISO 匯入、語言 UI、更新檢查、Mods／Achievements 管理頁、HMM registry 與連線前置測試，繼續使用上游；只改必要 runtime 分流與設定轉接（上游 `README.md:386`、`README.md:425`、`docs/mods.md:81`、`docs/xbox-live.md:22`）。
- Linux／macOS／Android／iOS、Vulkan／MoltenVK、手機 tilt／touch layout／OS lifecycle 與平台限定 Test，全部沿用上游；不移植到此 Windows 核心（上游 `README.md:359`、`src/test_options.h:181`、`src/test_options.h:280`；我們 `README.md:7`）。
- D3D11 renderer、老 GPU 的既有相容處理沿用上游；本核心只補探測／路由及同一份玩家資料的交接（上游 `README.md:296`；我們 `src/live/backend.cpp:747`）。
- 不為對等新增官方 Xbox 服務、排行榜／排名仲裁、Xbox Avatar inventory、DLL／XEX code mods，亦不要求複製每個上游效能實驗開關（上游 `docs/xbox-live.md:204`、`docs/mods.md:5`；我們 `src/guest_services.cpp:815`）。

## 本次查核範圍與限制

實際以 PowerShell `Get-Content`、`rg`、唯讀 Git 指令核對 README／release notes 至 v0.10.78、相關 docs、launcher exporter／Windows launch path／Test 清單，以及核心設定、匯入、profile／存檔／成就、輸入、Kinect、photo、D3D12／插值／快取。只寫本檔；未建置、未跑遊戲、未改上游、未執行示範腳本。上游工作目錄另有既存未追蹤 `src/nui_kinect.cpp`／`src/nui_kinect.h`，本表未以這兩檔作版本功能依據。

本表是靜態對等盤點與交付門檻，並非整合已完成聲明。負面搜尋範圍與推測標籤見 N；兩個 runtime 的實際互通、所有硬體校準與完整遊戲路徑仍須依上述清單另驗。
