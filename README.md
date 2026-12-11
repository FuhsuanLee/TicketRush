<<<<<<< HEAD
# TicketRush
=======
# TicketRush v0.1

TicketRush 是以 C11/POSIX 實作的高併發演唱會訂票示範系統，透過 TCP 傳輸自訂應用層協定。Client 使用 pthread 多執行緒；Linux Server 採預先建立 Worker 的多進程架構，並透過 POSIX 共享記憶體保存票券、座位、訂單與統計資料，再以跨進程 robust mutex 保護共享狀態。

## 建置與執行（Debian/Ubuntu）

```sh
make
./bin/server --port 8080 --workers 8
```

在另一個終端機執行：

```sh
./bin/client --host 127.0.0.1 --port 8080 --interactive
./bin/client --host 127.0.0.1 --port 8080 --stress --threads 100 --requests 1 --concert 2 --quantity 1 --scenario booking
make test
make benchmark
```

互動模式支援以下指令：`list`、`query ID`、`book USER ID QTY`、`my USER`、`cancel USER BOOKING`、`seats ID`、`status`、`quit`。

壓測 CSV 會寫入 `results/`。每次啟動 Server 都會建立全新的記憶體庫存。按 Ctrl-C 或傳送 SIGTERM 可正常停止 Server；Server 會回收 Worker，並移除具名共享記憶體物件。

## 壓測結果展示面板

用瀏覽器開啟 `ui/index.html`，匯入 `results/my_100_test.csv` 或 `results/my_500_test.csv`，即可查看並發用戶、成功/售罄數、延遲分布與座位圖。選擇搶票情境並設定初始票數；要顯示吞吐量，請輸入 Client 終端輸出的 `elapsed` 秒數。也可以依序加入多份 CSV 比較。座位圖依成功訂票數呈現售出總量。此頁面在瀏覽器本機讀取 CSV，不需要啟動 Server 或額外安裝套件。

## 預設演唱會

| 編號 | 演唱會 | 票數 | 票價 |
|---:|---|---:|---:|
| 1 | BLACKPINK Concert | 100 | 5800 |
| 2 | Taylor Swift Concert | 50 | 6800 |
| 3 | IU World Tour | 80 | 4800 |

以上為示範用資料，票價以整數表示。

## 架構與協定

請參閱[系統架構](docs/ARCHITECTURE.md)、[TRP v1 協定](docs/PROTOCOL.md)、[安全設計](docs/SECURITY.md)、[可靠性設計](docs/RELIABILITY.md)、[測試與實測結果](docs/TESTING.md)，以及[需求對照表](docs/REQUIREMENTS.md)。

## 團隊分工

繳交前請填入真實姓名與實際負責的功能模組，不要填寫未完成的工作。

| 成員 | 功能模組 | 實際貢獻 |
|---|---|---|
| [姓名] | [模組] | [實際完成內容] |

## 範圍與限制

目前版本將資料保存在記憶體中，Server 重啟後訂單會消失，庫存也會重設。CRC32 用來偵測封包意外損毀，不提供用戶端身分驗證或加密。若行程在持有 robust mutex 時異常終止，可能留下未完成的狀態更新；Server 會檢查共享狀態，若發現不一致就停止使用該鎖，避免繼續使用不可信資料。測試證據與仍需手動擷取的畫面請見測試文件與[截圖指南](docs/SCREENSHOT_GUIDE.md)。
>>>>>>> 5f35010 (初版：TicketRush 訂票系統與壓測儀表板)
