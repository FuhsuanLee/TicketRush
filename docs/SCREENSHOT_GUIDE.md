# Runtime screenshot guide

## 現場展示與截圖順序

1. 在 Mac 的專案根目錄執行 `bash scripts/verify_vm.sh SSH_ALIAS --demo`，將 SSH_ALIAS 換成 VM 的 SSH 別名。已在 Linux 專案目錄時執行 `make demo` 即可。建議終端機寬度至少 130 字元、高度至少 32 行。
2. 第一張保留日期、Linux 版本、CRC 測試、主行程及四個子行程的 PID／PPID。第二張保留 100 條連線、成功與售罄各 50 筆、50 個不同座位、庫存檢查、回收 Worker 與移除共享記憶體的結果。若單張能清楚顯示則可合併。
3. 在面板展開「匯入自己的 CSV 或調整設定」，選取本次取回的 `results/runs/vm.*/demo.*/booking.csv`，按「加入測試」。按「播放」，在部分座位售出後按「暫停」截圖。平均分區回放來自 Linux epoll，改區回放來自 macOS blocking 測試版，兩者皆為 8 個 Worker。現場展示使用 4 個。若簡報需要同環境對照，在 Linux 執行新版 `make test`，匯入同一個 `test.epoll.*` 目錄中的 `concurrency_100.csv` 與 `fallback_100.csv`。
4. 切換至「效能比較」，選取 4 個 Worker，保留實測日期、兩張圖及下方數據表。此頁呈現 2026-12-14 的歷史查詢測試。
5. 完整驗證另執行 `make test`，保留 Worker 補位後的 `restarts=1 inventory=PASS`、單 Worker 處理兩條不完整封包及 100 條正常連線的結果。將原始截圖放入 `screenshots/`，再於 [期末報告](FINAL_REPORT.md) 最後一節附上相對連結與日期。

## Detailed checklist

Capture genuine terminal screenshots on the Linux VM after running the commands. Keep the complete command and enough output visible; do not recreate output in an image editor. Save verified captures under `screenshots/` and note the capture date. The screenshots directory accepts tracked images.

1. Successful `make clean && make` build.
2. `ar t lib/libticketcommon.a` and `ldd bin/client` / `ldd bin/server`.
3. `ps -o pid,ppid,cmd --ppid <master-pid>` showing worker processes.
4. 100-client run showing concurrent connection count, measured metrics, and exact booking/sold-out totals; capture both `flash` and a `ramp` or `batches` arrival profile.
5. Interactive `menu` session showing live concert listings, per-zone prices and inventory, zone selection, booking, cancellation, seat status, and server status; direct command mode also supports `book USER ID QTY ZONE` and `zones ID`.
6. Corrupted CRC rejection and idle-client timeout demonstration.
7. Ctrl-C shutdown showing worker reaping, invariant check, and shared-memory removal.

Capture the actual Linux terminal, including the command, date and result. Include the monitor before and after replacement, the test log showing workers reaped and IPC removed, and the scaling summary.

For the dashboard capture, import the new CSV and show the completion timeline during playback plus per-zone demand and sell-out rates. The CSV now preserves real completion order and relative completion times; older CSVs do not include timestamps and should not be presented as a measured time curve.

For the multiplexing demonstration, capture the single-worker test with two pending headers and the 100-client race. Capture the matching blocking and epoll rows from the same comparison run, including first and subsequent P95.
