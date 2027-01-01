# 交接：新 Windows core

這份文件給上游 Free-Riders-Recompiled 的維護者。內容是這個 repo 的新 core 交出去之後，上游要知道的事：它是什麼、比舊 core 多了什麼、少了什麼、哪些已經決定不要了。

逐項的功能缺口與設定對照見 [UPSTREAM_PARITY.md](UPSTREAM_PARITY.md)，比對基準是上游 v0.10.78。本文件以作者（knuckleslee）的決定為準：兩份文件有出入時，以本文件為準。

## 1. 交接方式

- 上游用這個新 core **取代原本的 Windows core**。
- 外圍功能（連線、Mods、Avatar 模型等）**由上游在新 core 上重建**。新 core 照現況交出，交出前不先補這些功能。
- 只涵蓋 Windows（x64、D3D12）。Linux、macOS、Android 繼續用上游原本的程式，不受影響。

## 2. 執行需求

- Windows 10／11 x64。
- CPU 需要 AVX：整個程式以 `-march=sandybridge` 編譯，大約是 Sandy Bridge／Ivy Bridge 以上。實測過 i5-3470（Ivy Bridge）。
- 顯卡需要 D3D12（feature level 11_0 以上），且驅動要支援 Shader Model 6（著色器輸出是 DXIL）。實測過 RX 480。
- **不支援的機器交給上游決定：**
  - 沒有 AVX 的 CPU：新 core 不提供 SSE4.2 版本，上游決定要不要支援。
  - 沒有 D3D12 或不支援 SM6 的顯卡：建議由啟動器偵測後改用上游原本的 runtime（D3D11 後端）。

## 3. 高幀率與效能：以新 core 的做法為主

- **高幀率主線：遊戲邏輯固定 60 Hz，每次螢幕刷新依時間補幀。**
  - 每次刷新依顯示時間算出 alpha，在前後兩個邏輯幀之間內插。GPU 來得及就畫，來不及就跳過那次刷新，不會整檔降級。
  - 適用任何更新率與 VRR。
  - 邏輯和原版 60 Hz 完全相同，所以連線和 Kinect 也能使用。
  - 成本估計用最近樣本的 p90。margin 目標是 real p90 + blend p90 + 1 ms + 到達延遲 p90。
  - 實測（Core i7-6850K、RTX 3080 Ti、144 Hz 螢幕、預設畫質、比賽中）：133～144 FPS，margin 約 5～9 ms。
  - 程式碼在 `src/live/pacing_policy.h`、`src/live/pacing_driver.h`、`src/live/interp.*`、`src/live/device.cpp`。開啟 log 時，每 5 秒會寫一行 `LIVE pacing slots`。
- **上游的 Race step rate（縮短邏輯步長）不作為主線。**
- **新 core 也有邏輯倍率 x2、x3（120／180 Hz）：**
  - 保留為 Test 選項，只適用單機。
  - 已修正大量機關、計時、效果相關的異常，但**可能還沒有完全修好**。修正紀錄見 [LOGIC_RATE_NEXT.md](LOGIC_RATE_NEXT.md) 與 [LOGIC_RATE_INVENTORY.md](LOGIC_RATE_INVENTORY.md)。
  - **上游建立連線功能時，請在進入連線時自動退回 60 Hz。** 目前新 core 在倍率開啟時遇到連線 session 會直接報錯（`src/logic_rate.h` 的 `logic_rate_session_attempt`）。
- 新 core 的整體效能和舊 core 差距很大。本次交接沒有附同機對照數字。

## 4. 新 core 有、上游沒有（或做法更好）的功能

### 效能
- 整個新 core 的執行效能。
- 第 3 節的補幀。
- **第一次啟動就零停格：** 開機時依清單預編所有 PSO，畫面上顯示進度；第二次啟動用 pipeline library，速度更快。
  - 隨附的清單（830 個管線）是 2026-11 在 i5 上實際遊玩錄下的，交接時沿用沒有重錄。用目前的 build 跑一場比賽，只有 5 個項目找不到著色器，比賽中沒有等待管線的情況。上游加入新畫面或新功能後，需要重錄清單。

### 畫面
- **視窗形狀即時改變：** 拉動視窗或按 Alt+Enter，算圖比例和 HUD 版面直接跟著新形狀走，不用重開遊戲。上游 v0.10.71 改變形狀仍要重開。
- **寬螢幕選單：** 每個元素各自排版，選單的 3D 投影也跟著拉寬。
- **Render Size 以輸出解析度的百分比計算，縮放比例精確。**
- **畫質選項：** MSAA、異向過濾、Transparency AA、陰影解析度、速度模糊開關。
- **Photo Mode：**
  - 從比賽暫停轉盤進入（取代原本的 Kinect Guide 項目，B 鍵取消）。
  - 自由鏡頭、環繞鏡頭、儲存鏡頭位置、調整 FOV、滑鼠轉視角。
  - 進入時隱藏 2D 元素。選單內可以直接調整畫質選項。
- **視窗標題即時顯示 FPS**（`CORE_TITLE_STATS`）。
- **遊戲執行中不讓螢幕休眠。**

### 截圖
- 非同步截圖，按下時不會卡頓。
- 遊戲中按 PrintScreen 不會觸發 Windows 的桌面截圖。
- 長按截圖鍵 1 秒，直接開啟截圖資料夾。
- **建議在啟動器開欄位讓使用者設定：** 截圖鍵（`CORE_SCREENSHOT_KEY`）、截圖目錄（`CORE_SCREENSHOT_DIRECTORY`）、截圖格式（`CORE_SCREENSHOT_FORMAT`）。
- **格式建議預設 BMP：** 不需要壓縮，存檔最快，高速連按時最不會掉張。新 core 的預設就是 BMP。

### 操作
- **手把行為更貼近 No Kinect Patch：**
  - 比賽中右搖桿控制手臂方向；推超過 0.45 時送出遊戲的伸手旗標，任何路線都適用。
  - 游泳時按住 X 越久划得越快。
  - 這些行為是在 Xenia 上量測 No Kinect Patch 得到的，**沒有使用它的任何程式碼或檔案**。
- **滑鼠選單游標：**
  - 光球即時跟著滑鼠走，殘影跟著光球。
  - 只有滑鼠在畫面內移動時才接管，不跟手把或 Kinect 搶。
  - 平滑程度可以調：`CORE_MOUSE_SMOOTHING`、`CORE_KINECT_SMOOTHING`、`CORE_KINECT_FILTER`，數值越高越穩、越慢。
  - **建議在啟動器保留這三個調整選項。** 預設值之後會再提供建議；目前的測試包三個都設 20。
- **Kinect：**
  - Kinect 和手把、滑鼠可以交替使用。
  - 光球直接從關節位置計算，反應更快，也能用 `CORE_KINECT_FILTER` 調到和原版之間的任何程度。
  - 遊戲內的 Kinect Tuner 選項會直接開啟調整視窗。
  - 比賽中 Kinect 短暫跟丟人時，不會換掉賽車手的身體資料，所以 HUD 不會消失。
- **Kinect Guide 隱藏：** 新 core 有做。上游可以比照這個做法，處理其他的 Kinect UI 隱藏選項。
- **標題畫面的 SKIP 要按鍵才觸發**，游標停在上面不會誤觸。
- **成就介面從 My Data 選單進入**，風格比照遊戲原本的 UI。

## 5. 上游需要在新 core 上重建的功能

依 [UPSTREAM_PARITY.md](UPSTREAM_PARITY.md) 的編號整理，附上作者的決定。

| 功能 | 決定 |
|---|---|
| 連線：Xbox LIVE 模式、主機／伺服器、密碼、重連、線上身分 | 照上游重建 |
| 成就資料格式 | 建議統一改用 json |
| 成就入口 | 只留 My Data 選單；暫停介面、L3+R3、F1 都不保留 |
| PlayStation 手把（HID）、指定手把、震動 | 作者沒試過，交上游重建並驗證 |
| 2P 鍵盤綁定、手把重新綁定 | 同上 |
| Windows 觸控按鈕與觸控游標 | 同上 |
| 網路攝影機體感 | 同上 |
| 雙人模式（分割畫面、Tag、Relay、斷線重接） | 新 core 已有第二支手把、Relay 一鍵換人、Tag 雙方按 LT 牽手，但沒實測，交上游驗證 |
| 沒有 Avatar 模型時仍可參賽 | 上游獨有，建議重建 |
| 自訂 Avatar（VRM／GLB、男女體型、動畫） | 上游獨有，建議重建 |
| Super Sonic：保持在滑板上、全類型 | 此項涉及遊戲功能改變，建議將遊戲改做成 Mod 接口，把 Super Sonic 的變更改為從 Mod 載入 |
| 純色比賽載入畫面 | 上游獨有，建議重建 |
| Mods／HedgeModManager | 上游獨有，建議重建 |
| 麥克風語音指令 | 上游獨有，建議重建 |
| CPU 難度 | 交上游處理 |
| 遊戲文字語言、獨立配音 | 交上游處理（新 core 目前固定英文） |
| 世界大獎賽任務的超寬畫面、Damage Survival 計量表 | 新 core 有版面規則，待實測 |
| 啟動器參數與設定轉接 | 交上游處理，見第 7 節 |

## 6. 不保留的上游功能

| 功能 | 理由 |
|---|---|
| 自動跳過影片和 logo 的設定 | 效能問題已解決，不再需要 |
| 慢機跳過畫格（Off／Auto／Always） | 效能大幅提升，不再需要 |
| Sharp scaling（最近鄰放大） | 另有 AA 調整功能（MSAA、Transparency AA）取代 |
| 成就的 L3+R3、F1、暫停介面入口 | 只留 My Data 入口 |
| Race step rate 作為高幀率主線 | 由每次刷新補幀取代 |

## 7. 啟動器接線要注意的地方

- 上游啟動器會在兩個目錄參數後面加上 `--game-region=ntsc-us`，**新 core 目前遇到這個參數會拒絕啟動**（`src/main.cpp`）。
- 新 core 讀的是 `CORE_*` 環境變數，或執行檔旁的 `settings.ini`；上游傳的是 `SFR_*`。逐項對照見 [UPSTREAM_PARITY.md](UPSTREAM_PARITY.md) 的「啟動器與設定」。
- 幾個不能只換前綴的地方：
  - Render Size 要對到 `CORE_RESOLUTION_SCALE`（百分比）。`CORE_RENDER_SCALE` 是另一個整數倍的覆寫設定。
  - `CORE_PROFILE` 預設是 0，沒轉接就不會保存玩家資料。
  - `SFR_FRAME_LIMIT` 不該把補幀的張數也限成 60。
- 示範用的設定組合見測試包腳本 `play_tp.ps1`（不在 repo 內，可另外提供）。

## 8. 已知問題

- **比賽暫停轉盤的滑鼠操作停用中：** 轉盤有自己的游標程式，滑鼠對上去時 Y 軸會顛倒、X 軸不動，還沒找到正確的寫入點。選單的滑鼠操作正常。
- **低階內顯（例如 Radeon 8060S，180 Hz）上補幀幾乎沒有增加張數：** 每一個邏輯幀本身的畫面加上一張補幀，就已經用完一個邏輯步長的時間。
- 邏輯倍率 x2、x3 可能還有沒修到的異常（見第 3 節）。
- 測試 `live_smooth_time_warp` 不穩定，負載下容易失敗（約 3 次過 1 次），失敗的項目是邏輯時間和顯示時間的對應偏差要在 2 ms 以內。
- 每 5 秒一行的 pacing 紀錄，在某次比賽中只出現在後段，什麼時候開始寫還沒確認。
- **x1 邏輯比對（2026-12-03，4 場自動 Time Attack，輸入全程固定）：** 環數、名次、圈數四場都和基準相同，3 場完賽時間完全相同、1 場快 1 格；但 3 場出現持續上千步的軌跡分歧後又回到同一軌跡（兩場在同一賽道區域）。2026-11 的版本只會有 1～3 個單點差異。原因未查（可能是對時間敏感的機關，也可能是機器狀態），上游接手連線前要再驗證邏輯一致性。
- 沒在實機上確認：On Your Gear 轉滑板圖示在超寬螢幕下是否置中、Kinect 操作暫停選單。

## 9. 授權與來源

- 整個專案採 GPL-3.0。第三方元件與授權見 [THIRD_PARTY.md](../THIRD_PARTY.md)。
- `src/kinect/`：Kinect 感應器模組，來自上游 v0.10.37（commit `fcf9b77`），主要作者 knuckleslee，部分由 YuutaTsubasa 撰寫。25 個檔案未修改；`pause_gesture.h`、`window_placement.h`、`camera_debug.h` 有小幅接線修改；`nui_skeleton.h` 是新 core 的精簡版。詳見 `src/kinect/README.md`。
- `src/nui_kinect.cpp` 是新 core 的接線程式，語意參考上游的 `nui_hooks.cpp`。
- No Kinect Patch（CC BY-NC-ND）：只在 Xenia 上量測它的行為，**沒有使用它的任何程式碼或資料**。
- 重編譯的輸入是原版 `default.xex`（SHA-256 `3d58636bec9b92948f7dbe423c0aa96753349ba014194c4e62d2f809c14643a7`），和上游要求的相同。遊戲檔案不在 repo 內，由使用者自備。
