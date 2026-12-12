# Step 8 of the codelab, as root: freeze the reader. It stops beating; HAM kills it after two missed beats,
# SLM starts a new one, and the new one picks up the same camera.
pid=$(pidin -p camwatch -F "%a" | sed -n 2p | tr -d ' ')
echo "reader is pid $pid; SIGSTOP at $(date -u +%T)"
kill -STOP $pid
sleep 6
pidin -p camwatch arg
slog2info | grep "Component .camwatch" | tail -n 3
cat /data/codelab/slm.out
tail -n 8 /data/codelab/camwatch.log
