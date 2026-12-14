#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
case "${1:-blocking}" in
    blocking|epoll) modes=("${1:-blocking}") ;;
    both) modes=(blocking epoll) ;;
    *) echo 'Expected blocking, epoll or both' >&2; exit 2 ;;
esac
mkdir -p results/runs
run_dir=$(mktemp -d "results/runs/scaling.XXXXXXXX")
echo "Results in $run_dir"
port=$((30000 + $$ % 20000))
pid=
cleanup() {
    if [[ -n "$pid" ]]; then
        kill -TERM "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
}
trap cleanup EXIT

# Nearest lower-index P95 from the latency_us column. Separate the queueing
# delay of each connection's first request from later requests on that socket.
latency_p95() {
    awk -F, -v first="$2" '
        NR == 1 {
            for (i=1; i<=NF; i++) {
                if ($i == "request") request=i
                if ($i == "latency_us") latency=i
            }
            if (!request || !latency) exit 1
            next
        }
        (($request == 0) == first) { print $latency }
    ' "$1" |
        sort -n | awk '{v[NR]=$1} END {if (!NR) exit 1; printf "%.6f",v[1+int((NR-1)*95/100)]/1000}'
}

run_trials() {
    local mode=$1 workers=$2 log="$run_dir/server_$1_$2.log"
    local ready=0 repeat out csv first later
    ./bin/server --port "$port" --workers "$workers" --io "$mode" >"$log" 2>&1 &
    pid=$!
    for _ in $(seq 1 50); do
        kill -0 "$pid" || { cat "$log"; exit 1; }
        if ./bin/client --port "$port" --monitor --once 2>/dev/null |
            grep "workers=$workers/$workers .*inventory=PASS" >/dev/null; then
            ready=1
            break
        fi
        sleep 0.1
    done
    if (( ! ready )); then cat "$log"; exit 1; fi
    for repeat in 1 2 3 4 5; do
        echo "io=$mode workers=$workers repeat=$repeat"
        csv="$run_dir/query_${mode}_${workers}_$repeat.csv"
        out=$(./bin/client --host 127.0.0.1 --port "$port" --stress --scenario query \
            --threads 100 --requests 10 --concert 1 --arrival flash --csv "$csv")
        echo "$out"
        grep -q 'connections=100 completed=100' <<<"$out"
        grep -q 'success=1000 sold_out=0 other=0' <<<"$out"
        first=$(latency_p95 "$csv" 1)
        later=$(latency_p95 "$csv" 0)
        awk -v w="$workers" -v r="$repeat" -v mode="$mode" -v first="$first" -v later="$later" '
            /^success=/ {
                for (i=1; i<=NF; i++) {
                    split($i, pair, "=")
                    value[pair[1]] = pair[2] + 0
                }
                printf "%d,%d,100,1000,%.2f,%.2f,%.2f,%.2f,%s,%.6f,%.6f\n", w,r,value["throughput"],value["avg"],value["p95"],value["p99"],mode,first,later
            }' <<<"$out" >> "$run_dir/trials.csv"
    done
    kill -TERM "$pid"
    wait "$pid"
    pid=
    grep -q 'all inventory and seat invariants hold' "$log"
    grep -q 'shared memory removed' "$log"
    if grep -q 'worker replaced' "$log"; then
        echo "Worker restarted during scaling trial. See $log" >&2
        exit 1
    fi
}

echo 'workers,repeat,clients,requests,throughput_req_s,avg_ms,p95_ms,p99_ms,io,first_p95_ms,later_p95_ms' > "$run_dir/trials.csv"
for workers in 1 2 4 8 16 32; do
    for mode in "${modes[@]}"; do
        run_trials "$mode" "$workers"
    done
done

# Welford sample standard deviation across five independent client runs.
awk -F, -v expected="${#modes[@]}" '
    BEGIN { print "workers,runs,mean_req_s,sd_req_s,mean_p95_ms,sd_p95_ms,io,mean_first_p95_ms,mean_later_p95_ms" }
    NR > 1 {
        key=$1 SUBSEP $9
        if (!n[key]) keys[++groups]=key
        n[key]++
        a=$5-rate[key]
        rate[key]+=a/n[key]
        m2[key]+=a*($5-rate[key])
        b=$7-p95[key]
        p95[key]+=b/n[key]
        m2p[key]+=b*($7-p95[key])
        first[key]+=$10
        later[key]+=$11
    }
    END {
        if (groups != 6*expected) exit 1
        for(i=1;i<=groups;i++) {
            key=keys[i]
            if(n[key]!=5) exit 1
            split(key, parts, SUBSEP)
            printf "%d,%d,%.2f,%.2f,%.2f,%.2f,%s,%.6f,%.6f\n", parts[1],n[key],rate[key],sqrt(m2[key]/4),p95[key],sqrt(m2p[key]/4),parts[2],first[key]/5,later[key]/5
        }
    }' "$run_dir/trials.csv" | tee "$run_dir/summary.csv"
