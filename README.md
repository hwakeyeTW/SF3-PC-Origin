# SF3-PC-Origin

繁體中文｜[日本語](README.ja.md)

把玩家自己的《Shining Force III》三部曲與特典光碟（日文原版光碟或映像檔）轉成 Windows 原生程式。非官方，與 SEGA 無關；不是新作，是讓原本的遊戲能在 PC 上玩。需求見 [REQUIREMENTS.md](REQUIREMENTS.md)，製作過程見 [ROADMAP.md](ROADMAP.md)。
轉換後的程式與遊戲資料含有原作內容，請留在本機自用，不要散布。

## 遊玩

本 Fork v1.1.0 整合 [Origin v1.16.0](https://github.com/Chienlin1014/SF3-PC-Origin/commit/ef0ca0fea1ad8a094999b423a6c862ae0392cf59)，新增材質與全畫面濾鏡選項、可調 CRT-Lottes、30／60 FPS 顯示與清單式更新器。正式玩家套件以[本 Fork 的 Releases](https://github.com/hwakeyeTW/SF3-PC-Origin/releases) 為準：此版的標籤是 `hwakeye-mod-v1.1.0`，下載檔名是 `SF3-PC-Origin-hwakeye-mod-v1.1.0.zip`；請勿下載 GitHub 的原始碼 ZIP 或上游玩家套件。

1. **準備。** 把已建置的完整玩家套件解壓到可寫入的資料夾，開啟 `SF3-PC-Origin.exe`。不需另裝 Python 或開發工具。
2. **匯入。** 在想玩的作品旁按「從光碟轉換…」，選擇自己合法持有、未修改的日版映像 `.cue`（保留它引用的所有 `.bin`）。也可選擇光碟機中的原盤，但含音軌的實體光碟讀取尚未實機驗證。四部可各自安裝。
3. **遊玩。** 匯入完成後按「開始遊戲」。往後直接讀取啟動器旁 `games/` 中的資料，不用放入光碟或掛載映像。請保留合法原件作備份；匯入資料與保留的映像會分別占用空間，從光碟機安裝或重新匯入時也要預留暫存空間。

設定在啟動器旁的 `settings.ini`，四部共用 `saves/`，截圖在 `screenshots/`。

**線上更新：** 從 v1.0.0／v1.0.1 升級到包含 package.manifest 的版本，需依[安裝說明](docs/player/安裝說明.txt)首次手動安裝至全新目錄並移轉玩家資料，不可直接覆寫。之後可從啟動器檢查更新（自動檢查預設關閉）。新版更新器僅管理發行套件檔案的增刪改，若列管檔已修改、缺少或有未列管同名檔則停止，不改玩家資料。保留備份，勿使用上游更新器。

**從舊版升級：** 先在遊戲內存檔、結束程式並備份整個安裝資料夾，別只依賴舊即時存檔。從 v1.0.0／v1.0.1 升級到 v1.1.0 時依安裝說明手動移轉；已驗證既有相容匯入可使用。先前 v1.0.0 到 v1.0.1 的繁中修正本身不需要重新匯入或編譯。如果仍有 v1.0.0 以前匯入、尚未套用當時修正的第二部、第三部或特典，請在「重新轉換…」選「從本機資料重新編譯…」，不需原盤；第一部可略過。舊分層目錄先移轉。若原本只用上游版搭配映像遊玩，請從原盤或完整映像匯入一次。

[完整安裝說明](docs/player/安裝說明.txt)（支援光碟版本、舊資料移轉、空間及疑難排解）｜[玩家使用說明](docs/player/使用說明.txt)（操作、存檔與設定）｜[變更紀錄](CHANGELOG.md)。完整玩家套件根目錄也附有兩份說明，可離線查閱。

### 操作

| 動作 | 鍵盤 | 手把（以 Xbox 稱呼，其他依位置對應） |
|---|---|---|
| C 鍵（確定） | C、空白鍵 | A |
| B 鍵（取消） | X、倒退鍵 | B |
| A／X／Y／Z 鍵 | Z／A／S／D | X／LT／Y／RT |
| L／R 鍵 | Q／W | LB／RB |
| 移動 | 方向鍵 | 十字鍵、左搖桿 |
| 開始 | Enter | Menu |
| 切換倍速（最高 3×，音樂維持原速） | Tab | 按下右搖桿 |
| 遊戲內選單 | Esc | 檢視鍵 |
| 全螢幕／截圖 | F11／F12 | |
| 即時存檔／即時讀檔 | F1／F2 | （可自行指定） |

遊戲內選單分成遊戲、畫面、速度與聲音、語言與字型、數值與難度、按鍵六個分頁，用 Q／E（手把 LB／RB）或滑鼠切換；最下面一行說明選到的項目，標著「原版」的就是和原版相同的設定。
程式：`runtime/host/menu.cpp`（分頁與操作）、`pen.cpp`（與按鍵設定共用的繪圖）；測試：`tests/menu.py`（各種視窗大小的畫面、文字有沒有超出或重疊、每項設定用鍵盤與滑鼠都能改）。

都能在「按鍵」選單的「按鍵設定…」改，鍵盤與每一種手把各有自己的設定。
支援的手把：Xbox（XInput）、PlayStation（DualShock 4、DualSense）、Switch Pro、Joy-Con，以及其他 USB／藍牙手把。PlayStation 與 Switch 手把接上就能用，畫面顯示手把上印的名稱；按鈕依位置對應，所以 PlayStation 是 ✕ 確定、○ 取消，Switch 是下方的 B 確定、右方的 A 取消。
其他手把（例如 Saturn 造型的 USB 手把）先給一組常見的配置；按鍵不對就按 F3「依序設定」，照畫面提示逐一按下手把的按鈕，之後會記住。DualShock 3 要看 Windows 上的驅動程式；若同時開著 DS4Windows 這類轉換程式，請讓它隱藏原本的手把。
程式：`runtime/host/pads.cpp`（Windows 內建的 HID，每支手把一個等待資料的執行緒，不輪詢）、`input.cpp`、`keys_page.cpp`（設定畫面）；測試：`tests/pads.py`（用不存在的手把，不需要實體手把）。

畫面由自己的 GPU 繪圖產生（Direct3D 11，NVIDIA、AMD 皆可），內部解析度預設跟著視窗大小。
「畫面比例」預設 16:9：左右各多出 54 點，是遊戲真的多畫的場景（`runtime/core/hooks.cpp` 放寬遊戲自己的畫面外篩選），選單與對話框維持原位與原比例；影片、標題這類整頁的圖置中、左右留黑。可隨時切回 4:3，不影響存檔。
「語言」選單可隨時在繁體中文與日文（原版）之間切換，從下一句話起生效；選單與視窗的語言另外設定（繁體中文或日文，啟動畫面右上角的按鈕會兩者一起換），預設是繁體中文；玩家自己選了日文才會改用日文，之後就記住，不會自動切換。
日文介面的句子在 `runtime/host/ui_ja.inc`（中文原句對日文，程式用 `T(L"中文")` 查表，查不到就顯示中文），`tests/ui.py` 檢查有沒有漏掉的句子或不一致的格式；道具、魔法、職業的日文名稱在執行時從玩家的光碟讀出，不放在版本庫裡。
中文可以選字型：電腦裡的任何字型（預設微軟正黑體，由 GPU 以輸出解析度畫）或原版風格的點陣字，另有「字型加粗」。

人名在存檔裡一律是原版的日文編碼，兩種語言的存檔完全相同、可以互通；自己取的名字目前只能用取名畫面上的假名、英文與數字。
「畫面更新」可選每秒 30 張（原版，預設）或每秒 60 張：遊戲的一切都依每秒 30 張計時，所以遊戲本身不變，由自己的繪圖在兩張之間補畫一張——模型與人物各走一半，地面、天空與捲動也跟著走一半；新的一張因此晚一格（1/60 秒）顯示。
鏡頭切換、換場、影片與對不上的形狀照原樣顯示；遊戲加速時不補畫（`runtime/gpu/between.cpp`，無視窗時用 `--sixty 1`）。
「3D 材質濾鏡」可選原版（預設）、平滑（點與點之間漸層）、智慧放大（順著圖樣的輪廓重畫，線條乾淨、顏色分明），只影響立體的模型、場景、特效及有透視的地面與海面，文字、選單、頭像與地圖上的人物不變（`runtime/gpu/vdp1.hlsl`、`vdp2.hlsl` 及 `smooth.hlsli`，測試 `tests/textures.py`；無視窗時用 `--texture 0-2`）。
「2D 素材濾鏡」與 3D 設定獨立，預設原版；可選 Scale2x、MMPX、EASU 或 EASU＋弱／中／強 RCAS（分別為 1.0／0.5／0.2 stop；越小越銳化），對支援的平面素材（如部分角色、頭像以及由支援的透明前景圖層組成的人物）重建顏色。已辨識的翻譯字形、特殊混色或尚無法安全處理的素材仍維持原畫法；原生點陣文字與 HUD 沒有完整的語意分類，可能隨合格平面素材一起套用。不是整張畫面都放大，也不保證所有素材都套用。內部解析度為原生 1 倍時沿用原畫法，2–3 倍使用 2 倍材質、4 倍以上使用 4 倍材質；在暫停選單修改後，遊戲下次繪製新畫面時生效。
「全畫面濾鏡」可選關閉（清晰點陣）、關閉（柔化，維持原設定）、CRT 掃描線或 CRT-Lottes。兩個「關閉」選項都不套用新增後處理，只保留原有顯示縮放方式。CRT 為掃描線效果，不是完整映像管模擬；尺寸不適用時沿用原有顯示方式，不會降低內部解析度或縮小原有的顯示範圍。遊戲內選單與視窗「畫面」選單會顯示實際啟用／回退原因、來源及目標尺寸和兩軸倍率；暫停時調整內部解析度，須離開選單讓遊戲繪製下一張畫面。遊戲內文字亦屬最終畫面，程式的原生選單不受此效果影響。2D 素材的 EASU 及 RCAS 選項與全畫面濾鏡相互獨立。

CRT-Lottes 是可選的 CRT 風格 Shader，提供掃描線、曲面、遮罩、亮度等可調效果。第一次選擇時在背景載入與編譯，原效果仍會繼續顯示；準備好後自動套用，不需要重新啟動遊戲。遊戲內及視窗選單會區分選擇與實際生效狀態。啟用後可開啟 Shader 參數，調整時即時預覽，使用套用保存、取消復原、重設回到預設值；調整參數不需重新編譯。若元件缺失、載入失敗或尺寸不適用，會沿用原濾鏡。這是全畫面效果，不影響 2D／3D 材質濾鏡的獨立設定。

CRT-Lottes 是選用功能，需要 Windows 系統可載入 Microsoft Visual C++ v14 x64 Redistributable（版本至少 14.44.35207）。若確認執行階段缺少或版本過舊，遊戲會保留原濾鏡，並在畫面選單提供「複製 Microsoft x64 Runtime 下載連結」；這只會將 Microsoft 官方網址複製到剪貼簿，不會開啟瀏覽器或自動下載、安裝。請自行開啟 https://aka.ms/vc14/vc_redist.x64.exe 安裝最新版 x64 執行階段，再結束並重新開啟遊戲。其他載入失敗不一定與執行階段有關；本程式不會修改系統，也不會以內附 Python 的 DLL 取代此系統依賴。官方說明：https://learn.microsoft.com/zh-tw/cpp/windows/latest-supported-vc-redist 。
「水面修正」預設開啟：原版的船底永遠畫在海面前，看起來像浮在空中；開啟後水面下的部分會沉入海水（`runtime/gpu/water.cpp`，以貼圖內容辨認）。
「攻擊畫面填滿（去除上下黑邊）」預設關閉（原版）：攻擊畫面原本只露出一條（第一部 24 到 215 行，第二部 36 到 203 行，第三部與特典光碟 44 到 195 行），但遊戲其實把 240 行的天空、地面與模型都算好了，只在顯示時裁掉；開啟後由繪圖程式打開裁切，同一個鏡頭多看到上下的部分，地圖、城鎮、劇情與動畫不變，設定本身不寫進遊戲記憶體（`runtime/gpu/bars.cpp`；遊戲會略過完全落在窄帶外的多邊形，由 `runtime/core/hooks.cpp` 在原有的攔截點留下，不必重新轉換光碟；以攻擊畫面的程式 X014 辨認；無視窗時用 `--fill 0|1`，測試 `tests/fill.py [舊版.exe]`）。
存檔位置有兩個：主機記憶體（依部數約 5 到 9 份）與記憶卡匣（約 20 到 39 份），在教會「記録」時由遊戲詢問，檔案是 `saves/` 裡的 `SF3.bup` 與 `SF3-cart.bup`。
「即時存檔」（F1）把整台機器當下的狀態存成 `saves/quick/` 裡的檔案，戰鬥、對話、動畫中都可以；F2 立刻回到那一刻，關掉程式後仍可讀取。每部各一份，另外保留前一份（「遊戲」選單可讀）。它與遊戲自己的「記錄」分開：讀回時不會動到 `SF3.bup` 與 `SF3-cart.bup`。本版可讀取符合相容條件的 v102 即時存檔；由舊 1500 指令狀態讀回後維持原上限，請透過遊戲內記錄重啟以使用新 2000 指令上限（適用場景）。本版新增 v103 即時存檔不支援舊程式，正常遊戲記錄格式不變。長期保存請用遊戲內的記錄。做法在 `third_party/saturn-recomp/runtime/src/machine/state.cpp`，測試是 `tests/quick.py`、`tests/quick_keys.py`、`tests/quick_saves.py`。

倍速最高 3×，只在遊戲自己的場景有效，音樂與音效維持原速（聲音另有自己的時鐘）。按住按鍵的重複輸入依實際時間計算，每次按下方向鍵的最初一小段維持原速，所以輕按仍是走一步、選單動一格；電腦跟不上時倍速自動降低（`runtime/host/window.cpp` 的 `speed_choose`、`cpu_can`）。
「倍速」選單的「敵方回合加速」（關、1.5、2、3×，預設關閉）只在輪到敵人時加速，包含攻擊畫面與我方的反擊；我方回合、電腦操作的友軍、劇情對話與戰鬥結束後維持平常的速度。輪到誰直接看遊戲記憶體，不另外記錄（`runtime/core/turn.cpp`）。測試：`tests/speed.py`。

「減少停頓」讓主 CPU 在遊戲自己的場景以 Saturn 的 3 倍速計時（`runtime/host/window.cpp` 的 `sf3_cpu`；影片與標題不變，電腦跟不上時自動降低），縮短轉場與換人時畫面停住的時間；光碟資料也以 4 倍速送出，換場載入約縮短為三分之一；遊戲會把一些資料排到下次畫面更新時才複製到顯示晶片，接著就在同一塊記憶體準備下一張圖；CPU 太快會在複製前就蓋掉它（攻擊動畫的牆面因此出現雜色），所以有複製在排隊時回到原速（`sf3_copies_wait`）。關閉時與原本逐位元組相同。
本機匯入使用檔案及音軌按需讀取。只有開發用 CUE 入口使用上游映像快取。

同一位置會輪流載入許多程式。遊戲從光碟取出的每個磁區都會經過 `core.cpp` 的 `sh2_arrived`，由此記下哪個程式載入到哪裡；被蓋到的程式一律重新確認，優先採用紀錄上的那一個，並核對全部程式碼。沒有紀錄的情況（開機程式、剛讀回即時存檔）仍比對記憶體內容：較短的程式蓋不掉前一個較長程式的尾端，所以 `learn` 在確認某個程式時，另外記下能和其他程式分辨的位置，免得把新程式認成舊的（第二部樹海戰鬥開全體地圖會因此中斷）。測試：`tests/loaded.py`。
「數值」選單可在遊戲中調整經驗值、金錢、好感度、武器熟練度倍率、升級成長、敵人強度與持有金錢；其中「角色資料…」會另開視窗，可改每位角色的能力、屬性抗性、裝備、持有物、魔法、武器熟練度與友情值，裝備後的能力由遊戲自己的程式重算。第四個魔法原本只由武器決定，武器沒有附帶時可自選（存在名字欄位用不到的最後兩個位元組，`tune.cpp` 的 `unit_spells_keep` 每格補回）。「原版資料錯誤」預設修正：加洛修與巴納德的成長，以及敵人強度的順序（原版四片光碟的「較強」都比「非常強」更強）。「詛咒的武器與飾品」可設為無效（預設維持原版）：暫時拿掉記憶體中道具表的詛咒標記並清除同伴的詛咒狀態，不改光碟資料，敵人不受影響（`tune.cpp` 的 `curses_keep`）。經驗值最高 10×，每次行動仍最多 99 點、升一級；「場上角色經驗值都設為 99」只改戰場上還沒倒下的同伴（`tune.cpp` 的 `party_field`）。改到進度之前會先把存檔備份到 `saves/backup/`。

啟動畫面的「匯入存檔…」可以把 SSF（`Backup` 資料夾）與 Kronos（`bkram.bin`）的三部曲存檔帶進來，對方的檔案只讀不寫（`runtime/native/saves.cpp`、`saves_window.cpp`）。存檔內容三邊相同，不同的是外面的容器，以及中文化版改過的人名編碼；匯入時全部角色的名字換回原版的編碼。一律另存新編號，不覆蓋；模擬器的即時存檔（save state）不能轉換。測試：`tests/saves.py`、`tests/saves_window.py`。

### 隱藏挑戰：血雨部隊

第二部艾爾巴塞姆神殿之戰（`X1BTL218`）開始時，血雨部隊的國王會問要不要與他們為敵。選「否」就是原版；選「是」後六人解除原版的不受傷設定，可以打倒，並換上新的數值、魔法、必殺與特典光碟（沒有就用第三部）的造型。勝利條件不變，仍是打倒地下的假面邪教僧，六人不打也能過關。中文、日文模式都會問；「數值」選單可以關閉。

- 程式在 `runtime/core/blood.cpp`，掛鉤是 `games/*.json` 裡 `0B0000xx` 的鍵。造型由 `converter/blood.py` 從玩家自己的光碟取出，寫成 `games/sc2jp.blood`（含原遊戲的圖，不可散布）；沒有這個檔案時用原本的造型。
- 士兵、騎士、城堡在原版的指示是守住上層，而我方爬不上去。所以前面的人都倒下後，程式會讓下一位改追主角，一次一人，六人才都打得到。
- 只有我方的攻擊會傷到六人，否則敵人補上最後一擊，掉落物就沒了。各掉一件：國王 冷血戒指、主教 濕婆之劍、皇后 聖徒鐵錘、城堡 巨神戰斧、士兵 白銀長矛、騎士 零式羽翼。都是原版就有的物品編號，存檔不變，第三部與特典可以沿用。
- 冷血戒指的反擊率 +80 在原版第二部之後沒有作用（程式略過了這種加成）。現在六人戴的是 +80，我方戴的在第二部、第三部、特典都是 +20。

### 三部之間的差異（照原版保留）

- 導航（城鎮的 Z 鍵，列出地點並直接前往）第二部才加入，第一部沒有。A、C 調查，X 縮放，Y、L、R 視角，START 設定，三部相同。
- 同一個魔法在三部、在每個等級的畫面都可能不同。`tests/spells.py` 對三部各 24 種 × 4 級逐張與純直譯版比對，並輸出 16:9 總表。
- 特典光碟（`scpjp`，程式裡是 scenario 4）的程式載入位址與第三部相同，X002、X003 的內容平移過，所以另有自己的掛鉤位址；有專屬的 X1BTLP01～10（特別戰鬥）、KANSHO（角色鑑賞）等程式。測試時片號用 `P`。
- 進度繼承：前一部要存下「已通關」的進度，下一部開始時才會詢問；中途的進度不會被詢問。
- 各片的角色表、旗標、文字位址都不同：`games/scNjp.json` 的 `hooks`、`enter`、`memory` 以第三部的位址為名稱、對應到該片的位址，程式用 `sf3_at()` 換算。
環境變數 `SF3_SOFT=1` 改用硬體層的軟體畫面，找問題時對照用。

## 開發流程（第一部 GS-9175 V1.006、第二部 GS-9188 V1.003、第三部 GS-9203 V1.001、特典光碟 6106979 V1.000）

免光碟匯入的檔案布局、遊戲的讀取方式及與上游的差異，見[本機媒體讀取設計](docs/developer/no-disc.md)。

    python -X utf8 converter/convert.py games/sc3jp.json 光碟.CUE build/sc3jp/gen     # SH-2 → C++
    python -X utf8 build.py sc3jp                                                    # 編譯（VS 2022 Build Tools）
    bash run.sh sc3jp 輸出資料夾名 光碟所在資料夾 光碟.CUE --vblanks 1200 --input 900:START,905: --shot 1000

    python -X utf8 build.py native                                                   # 玩家用的程式 build/native/native.exe
    bash build/again.sh 3 執行過的資料夾 ...                                          # 併入 interpreted.txt 後重新轉換並編譯

執行後的 `interpreted.txt` 是沒轉換到、由內建直譯器代跑的位址；接在 convert.py 指令後面，就會記進 games/*.json，下次一起轉換。

## 檢查

以下從專案根目錄執行。先依測試目的選輸入，不必為每項測試都準備四張光碟：**測匯入邏輯用合成資料；測已安裝遊戲用 `Media.txt`；重現舊版圖形或直譯器對照才依工具要求準備 CUE。** 涉及遊戲資料、存檔或狀態檔時，請使用自己的合法測試副本，不要指向日常遊玩的安裝，也不要將遊戲媒體、轉換結果、存檔、快照或截圖提交到版本庫。

### 不需要遊戲資料

| 想確認什麼 | 從哪裡開始 |
|---|---|
| 已匯入媒體的選擇、缺檔與執行失敗是否正確回報 | `python -X utf8 tests/test_play_media.py`（不需遊戲 EXE） |
| 四部本地資料重新編譯流程、暫存與失敗保護 | `python -X utf8 tests/test_recompile.py`（合成資料＋測試編譯回呼，不等於真實 SH-2 重編） |
| 匯入格式、讀取與拒絕不正確資料 | 依 [test_media.py](tests/test_media.py) 檔頭在 Windows x64 開發者命令提示字元編出 `build/test_media.exe`，再跑 `python -X utf8 tests/test_media.py build/test_media.exe` |
| CD 音訊測試工具本身的判讀 | `python -X utf8 tests/media_audio.py --self-test`；這不會啟動遊戲或測到實際播放 |
| 原生 EXE 拒絕不支援的 `--coverage` | `python -B tests/test_coverage.py build/native/native.exe`；被測 EXE 應回傳 2，不建立或覆寫報告；測試通過時腳本回傳 0 |
| 更新器選版、套用與保留玩家檔案 | 依 [update.py](tests/update.py) 檔頭建置並執行合成交易測試。另依 [package_manifest_python.py](tests/package_manifest_python.py) 及 [update_manifest.cpp](tests/update_manifest.cpp) 執行雙語言清單與 ZIP 准入測試；故障注入是交易核心測試，不連線、不啟動真實新版 EXE、不代表實際線上更新。 |
| 日文 UI 翻譯與格式 | `python -X utf8 tests/ui.py` |
| 2D 素材濾鏡與解碼合成測試 | `python -B -X utf8 tests/material2d.py`（Windows x64、Visual Studio C++ 工具鏈；不需遊戲或 GPU） |
| 2D 材質標記、色盤變動與 GPU 資源生命週期 | `python -B -X utf8 tests/material2d_renderer_tests.py`（Windows、D3D11；合成資料，不需遊戲） |
| 全畫面濾鏡原生模組 | `python -B -X utf8 tests/screen_filter.py --run`（Windows、D3D11；使用合成資料，不開啟遊戲視窗） |
| CPU 轉換結果 | `tests/run_cpu.bat`：產生隨機程式，對照轉換碼、內建與另一套直譯器。 |

**批次匯入的 Launcher 測試**需要 Windows 與乾淨的玩家套件目錄（不是 ZIP），不需原盤。先使用 `python -X utf8 build.py native` 及 `python -X utf8 tools/package.py --librashader-dll <已驗證的 librashader.dll>` 建置；不要使用擺有玩家資料的 `dist/SF3-PC-Origin`。以下命令在暫存副本操作真正的 Launcher，以合成 CUE 替代玩家資料，僅替換 SH-2 編譯回呼；它不是四片實盤轉換證明。

```powershell
python -X utf8 tests/convert_all.py --package dist/SF3-PC-Origin
```

預設跑 `single`、`four`、`mixed`、`drives`、`cancel`、`again` 六種情境；單測取消可在命令尾端加 `cancel`。`--work` 可指定套件目錄以外的暫存父目錄。另驗四片真實批次時，提供四份合法副本及其 CUE 引用的 BIN；以下路徑請換成自己的：

```powershell
python -X utf8 tests/convert_all.py --package dist/SF3-PC-Origin --real-cues SC1.cue SC2.cue SC3.cue SCP.cue four
```

### 用已匯入的本地媒體測遊戲

在新的 PowerShell 視窗把 `SF3_MEDIA` 指向測試副本的 `Media.txt`。`tests/play.py` 會按媒體標頭選同目錄、同作品的 `.sf3`，未另設 `SF3_EXE` 時使用 `build/native/native.exe` 以 `--game`／`--media` 啟動，不讀 `build/discs.txt`。先建置原生 EXE，並準備畫面測試所需的 Pillow。以下 `qa` 路徑請換成自己的。

```powershell
$env:SF3_MEDIA = (Resolve-Path '.\qa\games\sc3jp\Media.txt').Path
$env:SF3_EXE = 'native/native.exe'
python -X utf8 tests/play.py - qa-boot 120 "20:C" 60
```

`-` 表示開機；要從先前狀態繼續，改填 `build/st/` 中配對的 `.state` 和 `.txt` 共用名稱。參數依序是起點、輸出名稱、執行的 VBlank 數、操作腳本、截圖間隔（可省）。請用新的輸出名稱，以免覆寫測試狀態或畫面。各次紀錄在 `build/play/輸出名稱/`；若此次產生 GPU 截圖，請先安裝 Pillow，否則製作縮圖總表 `build/play/輸出名稱.png` 時會報錯。

- **原盤與匯入檔的讀取比對**：在上一節的 `test_media.py build/test_media.exe` 命令後附上 `原盤.cue 已匯入目錄/Media.txt`，兩項實際輸入只讀。
- **受控 CD 音訊**：使用同一版程式碼編出的原生 EXE 與 `test_media.exe`、同作品的 `Media.txt` 和相符 `.sf3`、自身測試產出的 SATSTATE v102 或 v103（依實際起點版本）快照及其實際 VBlank；起點的 CD 音訊佇列須為空。語法為 `python -X utf8 tests/media_audio.py EXE Media.txt DUMP VBLANK [FIELDS]`。`--helper` 可指定測試輔助程式（預設 `build/test_media.exe`），`--game` 可指定 `.sf3`；場景未開 CD 混音時才用 `--force-exts` 強制兩輪 SCSP 外部輸入。腳本會開測試視窗並啟用音訊，`--volume` 可設 1–100，預設 10；不能用音量 0 的執行代替。通過表示受控 CD 指令可送到 SCSP 混音與 XAudio2，不代表劇情會自動播放或喇叭一定聽得到。詳見 [media_audio.py](tests/media_audio.py)。

### 原有開發診斷與 CUE 模式

不是所有開發工具都已改用 `Media.txt`。需走原有 CUE 流程時，請開未設定 `SF3_MEDIA`、`SF3_EXE` 的命令視窗。對會讀 `build/discs.txt` 的工具，該檔填入含 `SHINING_FORCE_3_1.CUE`、`SHINING_FORCE_3_2.CUE`、`SHINING_FORCE_3_3.CUE`、`SHINING_FORCE_3_P.CUE` 及所引用 BIN 的資料夾路徑。各工具需要的程式、場景或字型請依檔頭準備；以下不是玩家安裝步驟。

- **直譯對照**：`python -X utf8 build.py interp` 建置純直譯版。CUE 模式下，`tests/play.py` 可設 `SF3_DISC` 選片、`SF3_EXE=interp/interp.exe` 選直譯版；`tests/same.py` 對照代表場景的畫面與工作記憶體。
- **法術與場景**：`tests/spells.py 片號` 比較各法術等級；`tests/cast.py 法術:等級 ...` 看指定演出；`tests/scenes.py 片號` 比較場景。第三部 `KANSHO` 與 `AS_OKU` 缺資料，直接跳入並非有效驗收。`build/again.sh` 若更新 `games/*.json` 的進入點，請重新產生對應 `.sf3` 再測。
- **寬畫面與視窗**：`tests/wide.py 總表名 54 狀態檔[:長度[:操作]] ...` 製作寬畫面總表；`tests/widecmp.py 狀態檔 ...` 比對中央畫面與更新節奏；`tests/drive.py 程式 光碟.CUE 紀錄檔 "秒:按鍵 ..."` 操作真正的視窗。`run.sh … --wide 54` 可測 16:9。
- **GPU 與著色器**：`run.sh … --gpu-shots 倍率` 配合 `--shot` 輸出 `gpu-N.png`；`tests/gpu_compare.py`、`tests/shapes_compare.py` 做畫面比對。`--gpu-soft-sprites` 改用硬體模擬層已繪好的 VDP1 畫面；`--gpu-hide 遮罩` 才是隱藏所選圖層；`--gpu-late-memory` 用於對齊軟體版的取樣時間。除錯也可用 `SF3_CULL`、`SF3_CALLS`。修改 `vdp1.hlsl`／`vdp2.hlsl` 後，可用 `SF3_VDP1_CSO`／`SF3_VDP2_CSO`（絕對路徑）指定 `/Od`、`/O1` 編譯的著色器，比對原版畫面；`/D TEXTURE` 的版本用 `SF3_VDP1_SMOOTH_CSO`，連續色值另有捨入差異。
- **四部貼圖對照**：`python -X utf8 tests/textures.py [OLD.exe]` 仍使用 `build/discs.txt`、`build/native/games/` 的四份 `.sf3`、`build/st/` 中腳本列名的快照與同名 `.txt`、目前的 `build/native/native.exe`，以及 1.9.0 對照程式（預設 `build/native/native190.exe`）；另需 NumPy、Pillow 和 GPU。它以這些場景核對原版畫面、立體模型與前景平面圖，不能只給匯入後的 `Media.txt` 代替。
- **手把與設定視窗**：`tests/pads.py` 以合成手把事件測輸入；其 Python 入口會載入 `tests/window.py`，啟動時就讀 `build/discs.txt`。實際視窗案例還需要 Windows、Pillow、原生 EXE／語言檔、第三部 CUE、`.sf3` 與 `build/st/3t.state`、`3t.txt`；不需實體手把，但不是無媒體整套測試。

- **新增診斷**：`SF3_CULL`、`SF3_ROOM=0`、`SF3_ROOM_FIRST=100` 用於寬畫面繪圖上限及擴展空間；`SF3_VDP2_SMOOTH_CSO` 指定地面平滑 shader，`SF3_GPU_TIME=1` 在 GPU 截圖時輸出 VDP2 時間。`tests/boxes.py`、`tests/fill.py`、`tests/sixty.py` 與 `tests/menu.py` 分別供框線、攻擊畫面、補畫與選單診斷；依各腳本檔頭準備場景及測試環境。

## 翻譯

`lang/` 的檔案編譯時會複製到程式旁邊的 `lang/`，少了它們遊戲就是日文版：

- `sc3jp.zh-TW.txt`：UTF-8 譯文，一行一句，可用記事本改，重開遊戲生效。`{..}` 是遊戲的控制碼，要保留。`[*]` 是各檔共用的句子，`[檔名 大小 CRC]` 是該檔不同的句子，`[names]` 是人名對照。
- `font12.bin`：12×12 點陣字（Fusion Pixel，OFL 1.1）。`sc3jp.pic`：章節標題卡（特典是選單）與原版不同的部分，含原遊戲的圖，不在版本庫裡；沒有它時標題卡維持日文，其餘不受影響。
- 由 `SF3_TC_Patch` 產生：`converter/lang.py`（同時與補丁的成品逐碼核對）、`converter/font12.py`、`converter/pictures.py`。
- 譯文以陳志東的譯本為底，三部 16,509 句與特典獨有的 239 句已對照日文逐句校訂、統一為台灣用語：`converter/retold.tsv` 是重譯的句子（以補丁原句的 CRC 為鍵），`converter/wording.py` 是其餘句子的用詞規則。底稿在部分檔案裡留空的名稱表，由 `lang.py` 以「同一句日文」在其他檔案或光碟的譯文補上。
- 對話框一行可放 24 個全形字、一頁三行；目前最長 21 字。

執行時（`runtime/core/text.cpp`）從遊戲取字的地方換成我們的字，遊戲記憶體裡的日文不動。無視窗時用 `--lang 1`、`--font 字型名`。

## 遊戲程式裡的掛鉤

`enter` 列出的位址在該指令之前呼叫 `sh2_enter`，可以代替整個函式（翻譯用）。
`games/*.json` 的 `hooks` 列出位址，轉換器在該指令之後呼叫 `sh2_hook`（`runtime/core/hooks.cpp`）。只改暫存器、不改遊戲記憶體，所以能隨時開關。

## 目錄

`converter/` 轉換器；`runtime/core` 分派核心（部分來自 saturn-recomp）；`runtime/host` 視窗、手把、聲音；`runtime/gpu` 自己的繪圖；`games/` 各光碟的載入位址；
`third_party/saturn-recomp/` 硬體層（MIT，修改列在 CHANGES.md）。

## 需要什麼

玩：Windows 11（64 位元，測試環境）、支援 Direct3D 11 的顯示卡、自己的日文版光碟或映像檔。
編譯：Visual Studio 2022（或 Build Tools）的 C++ 工具、Python（開發時用 3.14）。版本庫裡沒有任何遊戲的程式、圖像、音樂或影片，也沒有轉換後的檔案；請不要散布 `.sf3`、`.faces` 與 `build/scNjp/` 的內容。

尚未測試：AMD 顯示卡、含音樂軌的實體光碟機讀取（映像檔與掛載的光碟機已測）、由人從頭玩到尾。

## 授權與來源

本專案自己寫的程式（`converter/`、`runtime/`、`tools/`、`tests/`、`build/`、`build.py`、`games/` 與說明文件）以 [MIT 授權](LICENSE) 開源。
MIT 授權**不包含**下列內容，它們照各自的授權，或屬於各自的權利人：

- 《Shining Force III》的著作權屬於 SEGA。這是非官方的愛好者專案，與 SEGA 無關。
- `third_party/saturn-recomp/`：[saturn-recomp](https://github.com/callumjenkins/saturn-recomp)（MIT，Saturn 硬體層），我們的修改列在該資料夾的 `CHANGES.md`；`runtime/include/saturn/sh2.h` 的大部分與 `runtime/core/core.cpp` 的一部分也來自它；其中的 Musashi、SoftFloat、MAME SCSP 部分見 `THIRD_PARTY.md`。
- [sfiii-native](https://github.com/mattkuhnQAAI/sfiii-native)（MIT，SFIII Native contributors）：另一個《Shining Force III》PC 版專案。修正硬體層的問題（光碟讀取、DMA、除法器、SCU DSP、備份記憶卡匣）時參考過它公開的修正，授權全文在 `docs/licenses/sfiii-native.txt`。轉換器、繪圖、翻譯與介面是本專案自己做的。
- `tests/oracle/saturnrecomp/`：saturn-recomp（MIT）的 SH-2 直譯器，只用來測試。
- `lang/font12.bin`：[Fusion Pixel Font](https://github.com/TakWolf/fusion-pixel-font)（SIL OFL 1.1，見 `lang/font12-OFL.txt`；它收錄的 Ark Pixel、Cubic 11、Galmuri 授權在 `docs/licenses/`）。
- [librashader](https://github.com/SnowflakePowered/librashader/tree/07ac790cdb9826f37cf8e1daf5011f03e3c4daa7)（獨立載入的 DLL 採 MPL-2.0，C API header 採 MIT）：固定原始碼、編譯方式及第三方授權索引見 [SOURCE.txt](third_party/librashader/SOURCE.txt)，完整授權文字與原始碼取得資訊隨玩家套件的 shader_runtime/ 提供。CRT-Lottes 著者 Timothy Lottes 的公有領域聲明保留於 shaders/screen/crt-lottes/。AMD FidelityFX FSR1（MIT）與 MMPX（MIT）授權亦隨套件附上。
- 繁體中文譯文（`lang/*.zh-TW.txt`、`converter/retold.tsv`，以及 `runtime/native/save_names.inc` 裡的中文人名）以陳志東的中文化為底，2026 年對照日文重新校訂。原譯的權利屬於原譯者，請勿用於商業用途。
