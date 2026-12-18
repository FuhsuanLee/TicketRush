# TicketRush v0.1

## 中文版

TicketRush 是以 C11/POSIX 實作的高併發演唱會訂票示範系統，使用 TCP 傳輸自訂應用層協定。Client 使用 pthread 多執行緒；Linux Server 使用預先建立的多進程 Worker，並透過 POSIX 共享記憶體保存票券、座位、訂單與統計資料，再以跨進程 robust mutex 保護共享狀態。

### 功能

- TCP Client/Server 與 TRP v1 二進位通訊協定
- 多進程 Server、共享記憶體與跨進程同步
- 互動式票券查詢、訂購、取消及座位狀態查詢
- pthread 壓力測試，可輸出延遲、吞吐量與 CSV
- 本機 CSV 測試結果面板，呈現統計資料與依訂單資料標示的分區座位圖

### 建置與執行（Debian/Ubuntu）

```sh
make
./bin/server --port 8080 --workers 8
```

另開一個終端機啟動互動 Client：

```sh
./bin/client --host 127.0.0.1 --port 8080 --interactive
```

互動模式輸入 `menu` 可開啟操作選單，即時查詢場次、各分區庫存與票價，選擇分區後訂票；輸入錯誤會重新提示，不會跳出選單。選單輸入 `0` 返回指令模式，輸入 `quit` 離開 Client。也保留指令模式：`list`、`query ID`、`zones ID`、`book USER ID QTY [ZONE]`、`my USER`、`cancel USER BOOKING`、`seats ID`、`status`、`quit`。直接指令省略分區時預設使用 VIP。互動連線閒置期限為 120 秒，超過期限會在下次操作時自動重連。

執行測試與基準測試：

```sh
make test
make benchmark
```

### 比較兩種連線處理方式

Server 預設使用 `--io blocking`，每個 Worker 一次服務一條 TCP 連線。要讓同一個 Worker 輪流處理多條連線，在 Linux 啟動時指定 `--io epoll`。

```sh
./bin/server --port 8080 --workers 4 --io epoll
```

2026-12-14 的 Linux VM 實測中，4 個 epoll Worker 的首次查詢 P95 平均為 0.83 ms，適合展示互動查詢。4 個 blocking Worker 的平均吞吐量最高，為 91,786 次查詢／秒。各組的五次平均與標準差見[測試結果](docs/TESTING.md#linux-verification-on-2026-12-14)。

- `make test-io` 可在 macOS 或 Linux 檢查 TRP 收送、分段與慢速接收。完整的 `make test` 在 Linux 依序測試兩種模式。
- `make scaling IO=epoll` 單獨測試 epoll。執行 `make compare` 可在相同負載下比較兩種模式，共 60 次。查看 `summary.csv` 的吞吐量與首次、後續請求 P95。
- 在已有 SSH 別名的 Mac，於專案根目錄執行 `bash scripts/verify_vm.sh SSH_ALIAS`，把 SSH_ALIAS 換成 VM 別名。腳本在 VM 家目錄下建立獨立的 `TicketRush-check.*`，傳送建置和測試所需檔案，執行完整測試、benchmark 及兩種模式比較，再將日誌與結果取回本機 `results/runs/vm.*`。遠端工作目錄保留供核對。

### 監控與復原

在 Debian／Ubuntu 安裝 `build-essential`、`bash`、`procps`。另開終端機執行以下指令。

```sh
./bin/client --port 8080 --monitor --once
./bin/client --port 8080 --monitor
```

加上 `--once` 會取得單次快照。持續監控每秒重新連線取樣，按 Ctrl-C 結束。畫面列出存活與設定的 Worker 數量、各槽位 PID、服務中的連線數、業務請求速率、訂票、取消、售罄、重啟次數及庫存檢查結果。`busy` 表示持有其他連線的 Worker 數，`connections` 為這些連線的總數。監控快照排除本次取樣連線。

在互動模式可輸入 `book_once 42 2 2 1 9001`，代表使用者 42 購買場次 2 特區兩張票，自訂重送識別碼為 9001。若回覆中斷，於同一次 Server 執行期間重送相同指令可取得原訂單。下一筆新訂單須使用新的正整數識別碼。一般 `book` 與選單每次確認都建立獨立訂單。

`make test` 執行協定、訂票、100 連線、Worker 補位、部分封包關機、逾時重連與排程測試。`make scaling` 依序測試 1、2、4、8、16、32 個 Worker，各執行五次 100 人 × 10 次查詢。測試、benchmark、scaling 的輸出各自放在 `results/runs/` 的新目錄，`make clean` 保留結果。詳見 [驗證步驟](docs/TESTING.md)。

### 壓力測試範例

以 100 位並發使用者搶購 50 張票為例：

```sh
./bin/client --host 127.0.0.1 --port 8080 \
  --stress --threads 100 --requests 1 \
  --concert 2 --quantity 1 --scenario booking \
  --csv results/flash_example.csv
```

搶票壓測未指定分區時，Client 會平均分配使用者到四區；`--zone 2` 可指定所有使用者搶紅區，或用 `--zone-mix P1,P2,P3,P4` 指定依序對應特區、紅區、黃區、看台的百分比（總和必須為 100）。例如 `--zone-mix 60,20,15,5` 代表特區 60%、紅區 20%、黃區 15%、看台 5%；Client 會依執行緒數分配最接近的整數人數，並列印實際分區人數。`--zone` 與 `--zone-mix` 不能同時使用。CSV 會記錄每次請求的分區，以及成功訂單的座位編號與總價，並寫入 `results/`。每次啟動 Server 都會建立全新的記憶體庫存。按 Ctrl-C 或傳送 SIGTERM 可正常停止 Server；Server 會回收 Worker，並移除具名共享記憶體物件。

可用 `--arrival flash|ramp|batches` 控制使用者進場時間。`flash` 是預設的同步開搶，執行緒先連線再等待統一放行。其餘模式到排定時間才開始連線。`--arrival ramp --duration 10` 會在 10 秒內均勻放入使用者；`--arrival batches --duration 10 --batches 10` 會分 10 批進場。新 CSV 會記錄每筆請求相對開跑時間的完成時間並按完成時間排序，儀表板可回放事件並顯示成功、售罄與其他請求的完成時間分布。

### 壓測結果面板

保留整個 `ui/` 資料夾並開啟 [index.html](ui/index.html)。平均分區採用 2026-12-14 Linux epoll 實測。「60% 首選特區 · 售罄改區」採用 2026-12-16 macOS blocking 測試版實測。兩者用於展示購票結果，環境不同，請勿直接比較效能。可慢放至 8 秒，圖表保留實測時間。「效能比較」仍使用 Linux 兩種模式的歷史查詢紀錄。

要在庫存全新的 Server 重跑改區實驗，可執行以下指令並將 CSV 匯入面板，連接埠請與 Server 一致。

```sh
./bin/client --port 18080 --stress --threads 100 --requests 1 --concert 2 \
  --quantity 1 --scenario booking --zone-mix 60,20,15,5 --fallback --csv results/fallback.csv
```

`--fallback` 僅供訂票壓測，表示模擬買家願意接受所有票價。首選分區明確回覆售罄或票數不足時，先依序試更便宜的區，再從略高於首選的價位往上試。每區最多一次，成功立即停止。逾時或斷線不重送。未加此參數時維持指定區，互動購票也不會自動改價。一次購票可包含多次請求，CSV 一列只記錄一次最終結果。

Linux 現場展示執行 `make demo`。從 Mac 遠端展示可執行 `bash scripts/verify_vm.sh SSH_ALIAS --demo`，將 SSH_ALIAS 換成已設定的主機別名。腳本會建立獨立工作目錄，啟動 4 個 epoll Worker，列出行程，執行查詢與 100 人搶票，檢查 50 個不同座位、庫存及關機日誌，最後取回本次 CSV 和日誌。詳見[截圖指南](docs/SCREENSHOT_GUIDE.md)。

用瀏覽器開啟 `ui/index.html`，匯入 Client 產生的 CSV，即可查看並發使用者、成功與售罄數、延遲分布及座位圖。分區摘要會列出各區需求數、售罄率、成功訂單、售出票數、票價與剩餘量，並隨壓測回放更新。新版 CSV 會自動帶入總耗時及測試情境。舊版請核對場次、情境並輸入 Client 的 `elapsed` 秒數。也可以依序加入多份 CSV 進行比較。新版 CSV 含實際分區與座位編號時，座位圖會依資料顯示售況；舊版 CSV 未記錄這些欄位，座位分布仍以示意呈現。此頁面在瀏覽器本機讀取 CSV，不需啟動 Server 或安裝額外套件。

### 預設演唱會

| 編號 | 演唱會 | 票數 | 起價 |
|---:|---|---:|---:|
| 1 | BLACKPINK Concert | 100 | 2880 |
| 2 | Taylor Swift Concert | 50 | 3800 |
| 3 | IU World Tour | 80 | 1880 |

以上為示範資料，以下價格均為整數新台幣。各場次分區票價如下：

| 演唱會 | 特區 | 紅區 | 黃區 | 看台 |
|---|---:|---:|---:|---:|
| BLACKPINK Concert | 5800 | 4880 | 3880 | 2880 |
| Taylor Swift Concert | 6800 | 5800 | 4800 | 3800 |
| IU World Tour | 4800 | 3880 | 2880 | 1880 |

### 專案文件

- [期末報告與實測圖表](docs/FINAL_REPORT.md)
- [系統架構](docs/ARCHITECTURE.md)
- [TRP v1 協定](docs/PROTOCOL.md)
- [安全設計](docs/SECURITY.md)
- [可靠性設計](docs/RELIABILITY.md)
- [測試與實測結果](docs/TESTING.md)
- [需求對照表](docs/REQUIREMENTS.md)
- [截圖指南](docs/SCREENSHOT_GUIDE.md)

### 限制

目前資料只保存在共享記憶體中，Server 重啟後訂單會消失，庫存也會重設。CRC32 用於偵測封包意外損毀，不提供使用者身分驗證或加密。若行程在持有 robust mutex 時異常終止，可能留下未完成的狀態更新；Server 會檢查共享狀態，若發現不一致便停止使用該鎖，避免繼續使用不可信資料。

---

## English Version

TicketRush is a high-concurrency concert ticket booking demo implemented in C11/POSIX. It uses TCP with a custom application-layer protocol. The client uses pthreads, while the Linux server uses preforked worker processes. Tickets, seats, bookings, and statistics are stored in POSIX shared memory and protected by a process-shared robust mutex.

### Features

- TCP client/server with the TRP v1 binary protocol
- Preforked server workers, shared memory, and process-shared synchronization
- Interactive per-zone inventory and pricing, booking, cancellation, and seat status
- pthread load testing with latency and throughput statistics and CSV output
- A local CSV results dashboard with metrics and zone/seat-level booking results

### Build and Run (Debian/Ubuntu)

```sh
make
./bin/server --port 8080 --workers 8
```

In another terminal, start the interactive client:

```sh
./bin/client --host 127.0.0.1 --port 8080 --interactive
```

Enter `menu` in interactive mode to query concerts, per-zone inventory and prices, then select a zone to book. Invalid input is re-prompted in place. Enter `0` to return to command mode or `quit` to exit the client. Command mode also supports `list`, `query ID`, `zones ID`, `book USER ID QTY [ZONE]`, `my USER`, `cancel USER BOOKING`, `seats ID`, `status`, and `quit`. The direct booking command defaults to VIP if the zone is omitted. Interactive connections use a 120-second idle timeout and reconnect automatically before the next command if needed.

Run tests and the benchmark:

```sh
make test
make benchmark
```

### Comparing connection handling

The default `--io blocking` assigns one connection per worker. Run `./bin/server --workers 4 --io epoll` on Linux to multiplex connections inside each worker. Use `make test-io` on macOS or Linux for local socket tests. The full Linux `make test` covers both modes. Run `make compare` for 60 trials comparing throughput, first-request P95 and subsequent-request P95. With an existing SSH alias, `bash scripts/verify_vm.sh SSH_ALIAS` runs the suite on a fresh Linux VM workspace and retrieves results to `results/runs/vm.*`.

The [Linux measurements](docs/TESTING.md#linux-verification-on-2026-12-14) show the lowest mean first-request P95 with four epoll workers (0.83 ms) and the highest mean query throughput with four blocking workers (91,786 req/s).

### Monitoring and recovery

Install `build-essential`, `bash` and `procps` on Debian/Ubuntu. Run `./bin/client --monitor` from another terminal for one snapshot per second or add `--once` for one snapshot. The monitor reports slot PIDs, live and busy workers, completed business operations per second, restarts and inventory consistency. Sampling uses a short-lived TRP connection and may queue under load.

For a retryable booking, enter `book_once 42 2 2 1 9001` in interactive mode. Repeat the same user, concert, quantity, zone and key to retrieve the original active order during this server lifetime. Choose a new positive key for a new order.

Run `make scaling` for five 100 × 10 query trials per worker count (1, 2, 4, 8, 16, 32). Test, benchmark and scaling runs get separate directories under `results/runs/`. Cleaning build products preserves measurements.

### Load Test Example

For example, run 100 concurrent users competing for 50 tickets:

```sh
./bin/client --host 127.0.0.1 --port 8080 \
  --stress --threads 100 --requests 1 \
  --concert 2 --quantity 1 --scenario booking \
  --csv results/flash_example.csv
```

When no zone option is supplied, booking stress threads are evenly distributed across all four zones. Use `--zone 2` to target Red only, or `--zone-mix 60,20,15,5` to assign 60% VIP, 20% Red, 15% Yellow, and 5% Stand users. Percentages must total 100; the client assigns the nearest whole number of users and prints the actual counts. `--zone` and `--zone-mix` are mutually exclusive. CSV output includes each request's zone ID and successful seat IDs and booking totals. Files are written to `results/`. Each server startup initializes a fresh in-memory inventory. Press Ctrl-C or send SIGTERM to shut down gracefully; the server reaps its workers and removes its named shared-memory object.

Use `--arrival flash|ramp|batches` to control when users start booking. `flash` is the default synchronized launch with preconnected sockets. The other profiles connect at the scheduled time. `--arrival ramp --duration 10` spreads users evenly across ten seconds, while `--arrival batches --duration 10 --batches 10` launches ten groups over that period. New CSV files record each request's completion time relative to the launch and are sorted chronologically. The dashboard replays events in that order and plots successful, sold-out, and other requests over time.

### Load Test Dashboard

Open the local `ui/index.html` with its sibling files in place. The dashboard replays an even Linux race and a macOS blocking fallback race. Compare inventory outcomes across these examples, not performance. The worker comparison uses the original Linux runs. For booking stress only, `--fallback` opts into all price tiers, trying cheaper zones first, then more expensive ones. Only explicit stock rejections trigger a switch. The default and interactive modes stay in the selected zone. For a fresh Linux demonstration run `make demo`, or `bash scripts/verify_vm.sh SSH_ALIAS --demo` from macOS. Import the resulting booking CSV separately for replay.

Open `ui/index.html` in a browser and import a CSV generated by the client to view concurrent users, successful and sold-out requests, latency distribution, and the seating chart. Per-zone cards show demand, sell-out rate, successful orders, tickets sold, price, and remaining inventory; they update during playback. New CSVs supply elapsed time and scenario. For legacy data, confirm the scenario and enter the elapsed seconds printed by the client. Multiple CSV files can be added for comparison. With the current CSV schema, the seating chart uses actual zone and seat IDs. Legacy CSV files do not contain those fields and are displayed as illustrative distributions. The page reads CSV files locally in the browser and does not require the server or additional packages.

### Default Concerts

| ID | Concert | Tickets | Starting price |
|---:|---|---:|---:|
| 1 | BLACKPINK Concert | 100 | 2880 |
| 2 | Taylor Swift Concert | 50 | 3800 |
| 3 | IU World Tour | 80 | 1880 |

These are demonstration values; prices are integer New Taiwan dollars.

Zone prices:

| Concert | VIP | Red | Yellow | Stand |
|---|---:|---:|---:|---:|
| BLACKPINK Concert | 5800 | 4880 | 3880 | 2880 |
| Taylor Swift Concert | 6800 | 5800 | 4800 | 3800 |
| IU World Tour | 4800 | 3880 | 2880 | 1880 |

### Project Documentation

- [Final report and measured results (Traditional Chinese)](docs/FINAL_REPORT.md)
- [System Architecture](docs/ARCHITECTURE.md)
- [TRP v1 Protocol](docs/PROTOCOL.md)
- [Security Design](docs/SECURITY.md)
- [Reliability Design](docs/RELIABILITY.md)
- [Testing and Results](docs/TESTING.md)
- [Requirements Mapping](docs/REQUIREMENTS.md)
- [Screenshot Guide](docs/SCREENSHOT_GUIDE.md)

### Limitations

Data is stored only in shared memory. Bookings are lost and inventory is reset when the server restarts. CRC32 detects accidental packet corruption; it does not provide user authentication or encryption. If a process terminates while holding the robust mutex, an update may be left incomplete. The server checks shared state and stops using the mutex if it detects an inconsistency, rather than continuing with untrusted data.
