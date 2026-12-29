# 操作設定（啟動器的 Controls 分頁）

誰用什麼玩、哪個按鍵做什麼，都在啟動器的「操作」分頁裡設定，存在
`settings.ini`，開始遊戲時以環境變數傳給遊戲。

此分頁提供於 Windows／Linux 桌面啟動器。Android 的 Java 啟動介面維持原樣，
沒有新增操作設定頁；Android 原生執行階段只在收到對應環境變數時套用這些設定。

## 誰用什麼

| 設定 | 選項 | 意思 |
| --- | --- | --- |
| 1P | 手把與鍵盤（預設）／手把／鍵盤 | 第一位玩家。鍵盤一直都在手把後面備著 |
| 2P | 手把（預設）／鍵盤／沒有 | 第二位玩家 |

1P／2P 各有自己的輸入來源、按鍵綁定與手把選擇。2P 預設用 1P 以外的下一支手把，
所以接上兩支手把就能直接進 Tag Race、Free Race 等雙人模式，不用改設定（Issue #518，見 [two-players.md](two-players.md)）。
鍵盤預設屬於 1P；只有一支手把時，把 2P 改成「鍵盤」才能兩個人玩。

## 哪一支手把是誰的

1P 與 2P 各有一個「用哪一支手把」的選項，列出**目前插著的手把**，可以直接指名：

- **自動（依順序）**：預設。誰先被電腦列出來誰就是 1P。
- **指名某一支**：只要它插著就是那位玩家的，不管電腦把它排在第幾個；**拔掉的話
  那位玩家就等它**，不會去搶別人手上那支。

手把的名字在 Windows 上是 XInput 的「Controller 1..4」，以及走 HID 讀的
「PlayStation controller」；Linux／Android 用 SDL 給的名字，同名手把會加上編號。
SDL 的選擇設定會保存裝置 GUID 與序號識別，讓啟動器與遊戲能找到同一支手把；
沒有序號的手把則依同型號裝置的列舉順序編號。**沒有序號的同型號手把若以不同順序重新連接，
可能需要重新選擇。** 舊設定中的 SDL 名字仍可使用，但必須只有一支符合，避免選錯手把。
Windows 版遊戲啟動時會把實際
分配印在記錄裡，想確認名字看這行就好：

```text
NATIVE_PAD player=1 name="PlayStation controller" chosen=asked
NATIVE_PAD player=2 name="Controller 1" chosen=order
```

`chosen=asked` 是照你指名的，`chosen=order` 是依順序拿到的。

## 預設按鍵

兩位玩家共用一個鍵盤，所以兩組預設鍵不會互相撞到：

| 功能 | 1P | 2P |
| --- | --- | --- |
| 十字鍵／左搖桿 | 方向鍵 | W A S D |
| A ／ B | Z ／ X | G ／ H |
| X ／ Y | C ／ V | T ／ Y |
| LB ／ RB | Q ／ E | 1 ／ 2 |
| LT ／ RT | R ／ F | 3 ／ 4 |
| Start ／ Back | Enter ／ Tab | 5 ／ 6 |
| 右搖桿（Kinect 游標） | I J K L | 數字鍵盤 8 4 2 6 |

手把預設就是手把自己：A 是 A、B 是 B。

## 換按鍵

在「設定按鍵」選一組（1P 鍵盤／1P 手把／2P 鍵盤／2P 手把），點某個功能的按鈕，
再按下想用的鍵或按鈕就換掉了。等待按鍵的時候，選單的方向鍵導覽會暫時關掉——
不然同一次按下會一邊綁定一邊把焦點移走。
手把綁定會讀取所有已連接手把的新按下事件，因此也可以直接使用第二支手把設定；
用來開啟綁定的按鈕須先放開，再按下才會成為新綁定。

兩件要知道的事：

- **一個按鈕被指派給別的功能之後，就不再做自己原本的事。** 把 Start 綁到 LB，
  LB 就是 Start，不會變成「兩個都按到」。
- **手把的類比搖桿不能換。** 搖桿讀的是位置不是按下與否，所以手把那兩組只列
  按鍵類的功能。鍵盤則連搖桿方向都可以綁，因為一個鍵只能是一個方向。

## 存在哪裡、怎麼傳給遊戲

`settings.ini`：

```ini
player1_device=both
player2_device=gamepad
player1_gamepad=PlayStation controller
player2_gamepad=
player1_keys=a=Z,b=X,start=Enter,...
player1_pad=a=a,b=b,...
player2_keys=...
player2_pad=...
```

環境變數：`SFR_PLAYER1_INPUT`、`SFR_PLAYER2_INPUT`、`SFR_PLAYER1_GAMEPAD`、
`SFR_PLAYER2_GAMEPAD`、`SFR_PLAYER1_KEYS`、`SFR_PLAYER1_PAD`、`SFR_PLAYER2_KEYS`、
`SFR_PLAYER2_PAD`。**沒有設就是預設值**，
所以一個在這個分頁出現以前寫下的 `settings.ini` 玩起來跟以前一模一樣。

鍵是用 Windows 的虛擬鍵碼記的，寫檔時盡量寫成名字（`Z`、`Enter`、`Numpad 8`），
認不得的就寫數字。Linux／Android 的 SDL 版會把這些碼翻成自己的 scancode，所以
一份設定檔在哪個平台都是同一個鍵。

實作在 [`input_bindings.h`](../src/input_bindings.h)；遊戲端在
`NativeInput::set_player`，啟動器端在 `launcher_main.cpp` 的 `controls_settings`。

## 各按鍵的功能與按鍵提示（Issue #284）

沒有 Kinect 的玩家不知道哪個按鍵對應哪個體感動作（例如飛行要做的 T 字姿勢），所以：

- **啟動器「操作」分頁的「各按鍵的功能」**列出每個動作（蹲下、跳躍、踢地加速、煞車／抓取、轉彎、
  前傾加速、空中特技、站姿、左右招式、飛行、道具、舉手、往左右伸手、牽手、Relay 換人、暫停與選單）
  在手把與鍵盤上的按鍵，**依照下方的按鍵設定**（重新綁定之後跟著變）。有第二位玩家時可以切換顯示誰的按鍵；
  接著 PlayStation 手把時手把欄用 ✕○□△ 的名稱。Android／iOS 上兩欄是「觸控」與「手把」。
  對應表與文字在 [`control_prompts.cpp`](../src/control_prompts.cpp)。
- **遊戲中的按鍵提示**：遊戲顯示示範姿勢的小人（教學、比賽中的提示）時，在小人下方畫一個小框，
  例如「HOLD Ⓐ」。用 Xbox 手把顯示 A／B／X／Y 的彩色圓鈕，PlayStation 手把顯示 ✕○□△，鍵盤顯示鍵名，
  觸控顯示畫面按鈕的名稱，依玩家最後用的裝置而定。用 Kinect 或攝影機操作的玩家不顯示。
  啟動器「按鍵提示」開關（`SFR_BUTTON_PROMPTS`，預設開）。

### 怎麼認出小人在做什麼姿勢

小人是 2D 圖片：遊戲把所有姿勢的動畫畫在約十張 1024×1024（格式 20）的圖集裡，每格一張，一張圖集放好幾段動作，
動作會從一張圖集接到下一張（例如身體後傾的最後兩格在下一張圖集）。所以：

1. **哪一張圖集**：看內容，不看位址（每次載入的位址不同）：圖集一 MB 內每 KB 取 64 bytes 算 FNV-1a
   （`picture_hash`），每張貼圖第一次被畫和之後每秒重算一次。
2. **哪一格**：繪製用的貼圖座標中心落在哪個區塊（`guide_action` 的表）。站著側身（自動加速，手把不用按）
   的格子明確標成「不提示」；兩個姿勢之間的過渡格沿用小人上一個姿勢，直到小人消失超過半秒。
3. **畫在哪**：圖片的版面座標經過與 HUD 相同的換算（超寬畫面的 16:9 區域、2P 分割的視窗），
   得到在畫面中的位置；提示在 present 時畫在小人正下方（`native_presentation.cpp`，像素字與色塊）。
   2P 分割畫面時看小人在哪一半決定是哪位玩家。

已對照的姿勢：教學第一課的前傾加速（左類比上）、第二課的前傾／後傾轉彎（左類比左右）。
其他（T 字飛行＝按住 A、舉雙手＝右類比上、伸手＝右類比左右、蹲下／跳＝按住／放開 A、踢腿＝X、正面站立＝煞車）
是依圖集畫面判斷的；圖集與格子在註解裡。腳踏車的握把姿勢沒有對應的按鍵說明，所以不提示。

診斷：`SFR_GUIDE_TRACE=1` 記錄小人每一格（圖集雜湊、貼圖座標、判定的動作、位置），`=2` 連其他同尺寸圖集的
貼圖也記；`SFR_BUTTON_PROMPTS=xbox|playstation|keyboard|touch` 固定用某種按鍵圖示（截圖用）。
`SFR_ASPECT_TRACE_SHOTS=1` 讓 `SFR_ASPECT_TRACE` 記錄 `SFR_SCREENSHOT` 會存下的那幾格（`shot=` 是檔名編號）。

## 截圖

分頁最下面的「截圖」：截圖按鍵（預設 F12）、手把的分享鍵（Windows 以外）、格式（PNG／JPEG）和
資料夾（預設是「圖片」裡的 Free Riders Recompiled）。玩家操作已經用到的鍵不能選。手機上沒有這一節。
細節見 [截圖](screenshots.md)。

## 用手把操作啟動器

整個啟動器都能只用手把操作：

- **LB／RB** 切換設定分頁，切過去時第一個選項會亮起。
- **十字鍵／左類比** 在選項之間移動；設定面板和下方的按鈕是同一頁，往上往下就能進出面板。
- **A** 按下按鈕、切換開關、打開下拉選單（選單裡用十字鍵選，A 確定）。
- **滑桿**（音量、比賽畫面更新間隔）選到後直接用 **左右** 調整，不必先按 A。
- **B** 離開，**START（☰）** 開始遊戲。

例外：「瀏覽…」會打開 Windows 的檔案對話框，那個視窗無法用手把操作；路徑也可以直接打字。

測試用（`launcher_main.cpp`）：`SFR_LAUNCHER_INPUT_SCRIPT="rb@3,down@4,a@5"` 以腳本手把操作
（`按鍵@秒[+持續秒數]`，秒數以 60 格計），`SFR_LAUNCHER_SHOTS=<資料夾>` 與 `SFR_LAUNCHER_SHOT_EVERY=<格數>`（Windows）
定期存截圖，`SFR_LAUNCHER_NAV_TRACE=1` 在 stderr 記錄焦點落在哪個項目。
