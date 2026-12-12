# Step 9 of the codelab, as root: freeze the camera instead of the reader. Now the reader is fine and the
# camera is quiet: its kernel timeout fires once a second, it keeps beating, HAM leaves it alone.
pid=$(pidin -p camwatch -F "%a" | sed -n 2p | tr -d ' ')
echo "reader is pid $pid; sensor service SIGSTOP at $(date -u +%T)"
slay -s SIGSTOP -f sensor
sleep 3
slay -s SIGCONT -f sensor
echo "sensor service SIGCONT at $(date -u +%T)"
sleep 2
pidin -p camwatch arg
tail -n 7 /data/codelab/camwatch.log
