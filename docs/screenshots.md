# 截圖（knuckleslee 的非同步截圖，PR #467）

日期：2026-12-24。

## 玩家看到的

- 遊戲中按 **F12**（啟動器「控制器與按鍵」分頁最下面的「截圖」可以換鍵或清掉）就存一張截圖，畫面中間
  出現約兩秒的 `SCREENSHOT SAVED`。Linux／macOS 上手把的 SDL misc 按鍵也可以截（Xbox
  Series 的分享鍵、Switch 的擷取鍵、PlayStation 5 的麥克風鍵；PS5 的 Create 鍵已經是 Back），可以關掉。
- 存成 **PNG**（預設，像素完全一樣）或 **JPEG**（品質 92、不降色度取樣；比賽畫面約是 PNG 的三分之一到五分之一大）。
- 預設資料夾是使用者「圖片」裡的 `Free Riders Recompiled`：Windows 用系統的「圖片」資料夾
  （`CSIDL_MYPICTURES`，被搬到別處也跟著走），Linux 用 `XDG_PICTURES_DIR`（環境變數或
  `user-dirs.dirs`，沒有就 `~/Pictures`），macOS 用 `~/Pictures`。啟動器可以換資料夾，
  相對路徑從啟動器所在的資料夾算。
- 檔名 `2026-12-24_15-30-12_FreeRiders.png`，同一秒第二張加 `_2`。
- 截的是**遊戲的畫面，以渲染尺寸**：不含觸控按鈕、幀率顯示、暫停手勢的量表、按鍵提示、成就
  通知和 Avatar 的提示文字（這些都是顯示時才畫上去的）。遊戲只畫了一部分（載入畫面的
  880x720）或有自己的比例（超寬視窗裡的 16:9）時，照視窗的樣子拉伸、兩側補黑，跟
  `SFR_SCREENSHOT` 一樣。
- Print Screen 不當預設：Windows 11 按它會開剪取工具。玩家操作已經用到的鍵不能選（遊戲會兩個都
  收到），啟動器會播錯誤音並說明；之後才把同一個鍵設成操作鍵的話，那個鍵留給操作，遊戲不拿它截圖
  （`SFR_SCREENSHOT_KEY=none`），啟動器也會顯示原因。

## 不會卡

舊的 `SFR_SCREENSHOT`（測試用）是 `readback_color()`：送出指令、等 GPU 做完、再讀，在遊戲的
執行緒上。玩家的截圖改成：

1. 按下的那一格，`present()` 把要求放進這一格的 `present_state`。
2. `present_frame()`（可能在 render thread）在**這一格自己的指令清單**裡，畫上視窗之前加一個
   `color` → readback 緩衝的複製（Vulkan `vkCmdCopyImageToBuffer`、D3D12 `CopyTextureRegion`
   照 `GetCopyableFootprints` 的 256 對齊列、D3D11 Plume 的 `copyTextureRegion`），不另外送出、
   不等。
3. 四次 present 之後（下一格送出前會等這一格；保留畫面 `SFR_INTERP_KEEP` 會再跑一次），遊戲執行緒
   把它交給截圖執行緒：map、去掉列的對齊、照視窗拉伸、編碼、寫檔、寫 log。
4. 用完的緩衝回到遊戲執行緒才釋放；關遊戲時 `~Impl` 先等 GPU 閒下來，再停掉截圖執行緒、放掉
   緩衝，才拆裝置。

PNG／JPEG 編碼器是自己寫的（`src/image_encode.cpp`，跟 `image_decode.cpp` 同樣理由：建置裡沒有
zlib 也沒有 JPEG 函式庫，SDL 2 也沒有存 PNG）。PNG 是固定霍夫曼碼的 DEFLATE＋雜湊鏈 LZ77，
每列挑絕對值和最小的濾波。720p 的比賽畫面 PNG 約 47–68 ms、JPEG 約 18–31 ms（含寫檔），都在截圖執行緒上。
`sfr_screenshot_test` 用 `image_decode` 解回來比對（PNG 逐像素一樣、JPEG 平均誤差 < 4）。

### 量測（2026-12-24，tailsmachine，1280x720，Dolphin Resort 比賽中，60 FPS）

`SFR_TEST_SCREENSHOT_AT=15000,15200,15400,15600` 在那幾次 present 截圖，並把前後各十次
present 的間隔寫進 `SCREENSHOT_FRAMES`。`SFR_TEST_SCREENSHOT_SYNC=1` 改用舊的同步讀回（並在
遊戲執行緒上編碼）來比較。

| | 截圖後第一格 | 之後 | 拿到畫面（要求到讀完） | 編碼＋寫檔 |
| --- | --- | --- | --- | --- |
| D3D12 非同步 | 9.8／16.8／16.6／16.3 ms | 15.6–17.4 ms | 61–68 ms | 47–68 ms（另一條執行緒） |
| Vulkan 非同步 | 8.6／17.2／17.0／16.1 ms | 15.4–17.2 ms | 61–70 ms | 47–67 ms（另一條執行緒） |
| D3D12 同步（舊） | 55.6／51.3／75.2 ms | 之後幾格擠在一起追 | 2.5–4.2 ms | 46–69 ms（遊戲執行緒） |
| Vulkan 同步（舊） | 53.8／52.3／79.8／79.7 ms | 同上 | 2.4–9.6 ms | 48–68 ms（遊戲執行緒） |

非同步時，截圖前後的間隔跟平常一樣（約 16.7 ms，第一格的 9 ms 是前一格 23 ms 之後的追趕，截圖
之前就有）。同步時那一格多 35–63 ms。截出來的 PNG 跟同一格 `SFR_SCREENSHOT` 的 BMP 逐像素
相同（D3D12）。

## 各平台

- **Windows**：鍵盤。手把走 XInput，沒有分享鍵（Xbox Series 的分享鍵被遊戲列拿去）；Sony 手把的
  Create 鍵已經對到 Back。遊戲列（Win+Alt+PrtScn）和 Steam 的截圖照樣可以用，那兩種會含視窗上
  看到的一切。
- **Linux／Steam Deck**：鍵盤＋SDL 的 misc 鍵。Steam Deck 上 Steam 自己的截圖（STEAM＋R1）存在
  Steam 的截圖庫，含觸控以外的一切；兩種都能用。
- **macOS**：同 Linux（SDL）。
- **Android**：不提供。系統的截圖（電源＋音量下）就在手邊，而且存到相簿看得到；遊戲自己存的檔要
  經過 MediaStore 才會出現在相簿，也沒有鍵盤可按。啟動器在手機上傳 `SFR_SCREENSHOT_KEY=none`，
  設定也不顯示。系統截圖會含觸控按鈕。
- **iOS**：同 Android。

## 設定與變數

啟動器的 `settings.ini`：`screenshot_key`（鍵名，`none` 沒有）、`screenshot_pad`、
`screenshot_directory`（空＝預設）、`screenshot_format`（`png`／`jpeg`）。傳給遊戲的是
`SFR_SCREENSHOT_KEY`、`SFR_SCREENSHOT_PAD`、`SFR_SCREENSHOT_DIR`、`SFR_SCREENSHOT_FORMAT`
（`src/screenshot.h`）。

測試用：`SFR_TEST_SCREENSHOT_AT`、`SFR_TEST_SCREENSHOT_SYNC`（上面）。`SFR_SCREENSHOT`（每 N 格
存 BMP，含成就通知）不變。

log：`SCREENSHOT saved=<路徑> size=WxH read_ms=… encode_write_ms=…`，失敗是
`SCREENSHOT failed=<原因>`（畫面上 `SCREENSHOT FAILED`），沒有資料夾是 `SCREENSHOT refused=no_folder`。

## 跟他的版本不同的地方

- 他的預設鍵是 Print Screen（並擋掉 Windows 的 Print Screen），這裡是 F12，不碰系統的鍵。
- 他的預設資料夾是 exe 旁邊的 `screenshots`，這裡是「圖片」。
- 他有 BMP，這裡只有 PNG 和 JPEG。
- 他按住一秒會開資料夾；這裡改由啟動器的「開啟資料夾」。
