#!/usr/bin/env bash
# job.sh — start and stop long jobs safely (DESIGN_v0 14, TOOLCHAIN_NOTES 16; rules of 2026-12-08 after the process-kill incident).
#   job.sh start NAME CMD...   start CMD in its own session (setsid); record PGID, command line and start time in $JOBS/NAME.pgid; output in $JOBS/NAME.log
#   job.sh status NAME         show the recorded job and whether its group is alive
#   job.sh stop NAME           stop exactly that process group, after the checks below; one job per call
# Checks before stopping: the recorded PGID exists, /proc/<pgid>/cmdline equals the recorded command line, the group is not this shell's
# session or process group nor one of its ancestors'; the members (PID, PPID, command line) are written to $JOBS/NAME.stop.log; more than 10 members,
# or any member whose command line names tmux, sshd, systemd, claude, overleaf or docker -> abort and report (exit 3). Never kills by user, name or pattern.
set -u
JOBS=${JOBS:-/data/home/xuxin/supernode_lu/run/jobs}; mkdir -p "$JOBS"
cmd=${1:-}; name=${2:-}; [ -n "$cmd" ] && [ -n "$name" ] || { echo "usage: job.sh start|status|stop NAME [CMD...]"; exit 1; }
rec=$JOBS/$name.pgid
case $cmd in
start)
  shift 2; [ $# -gt 0 ] || { echo "no command"; exit 1; }
  [ -e "$rec" ] && [ -d /proc/$(head -1 "$rec") ] && { echo "job $name is running (pgid $(head -1 "$rec"))"; exit 2; }
  setsid bash -c "$*" > "$JOBS/$name.log" 2>&1 < /dev/null &
  pid=$!; sleep 0.2
  printf '%s\n%s\n%s\n%s\n' "$pid" "$(tr '\0' ' ' < /proc/$pid/cmdline 2>/dev/null)" "$*" "$(TZ=Asia/Shanghai date '+%F %T')" > "$rec"
  echo "started $name pgid $pid";;
status)
  [ -e "$rec" ] || { echo "no record $rec"; exit 1; }; p=$(head -1 "$rec")
  echo "job $name pgid $p started $(sed -n 4p "$rec"): $(sed -n 3p "$rec")"; [ -d /proc/$p ] && echo alive || echo "not running";;
stop)
  [ -e "$rec" ] || { echo "no record $rec"; exit 1; }; p=$(head -1 "$rec"); want=$(sed -n 2p "$rec")
  [ -d /proc/$p ] || { echo "job $name (pgid $p) is not running"; exit 0; }
  have=$(tr '\0' ' ' < /proc/$p/cmdline); [ "$have" = "$want" ] || { echo "ABORT: /proc/$p/cmdline differs from the record"; exit 3; }
  [ "$(ps -o pgid= -p $p | tr -d ' ')" = "$p" ] || { echo "ABORT: $p is not a process-group leader"; exit 3; }
  a=$$; while [ "$a" -gt 1 ]; do                                   # not our own group / session or an ancestor's
    for f in pgid sid; do [ "$(ps -o $f= -p $a | tr -d ' ')" = "$p" ] && { echo "ABORT: $p is the $f of this shell or an ancestor ($a)"; exit 3; }; done
    a=$(ps -o ppid= -p $a | tr -d ' '); done
  log=$JOBS/$name.stop.log; { echo "== $(TZ=Asia/Shanghai date '+%F %T') stop $name pgid $p"; ps -e -o pid=,ppid=,pgid=,args= | awk -v g="$p" '$3 == g'; } >> "$log"
  n=$(ps -e -o pgid= | awk -v g="$p" '$1 == g' | wc -l)
  if [ "$n" -gt 10 ] || ps -e -o pgid=,args= | awk -v g="$p" '$1 == g' | grep -qiE 'tmux|sshd|systemd|claude|overleaf|docker'; then
    echo "ABORT: group $p has $n members or a protected process (see $log); report instead of killing"; exit 3; fi
  kill -TERM -- -"$p" && echo "sent TERM to group $p ($n processes); members in $log";;
*) echo "unknown command $cmd"; exit 1;;
esac
