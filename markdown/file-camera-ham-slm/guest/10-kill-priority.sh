# Step 10 of the codelab, as root: why step 7 starts HAM with "on -A root,deny,priority".
# Stops the codelab's SLM and HAM, then three times: fresh sensor service, a reader, SIGSTOP it,
# SIGKILL it from a shell at the given priority, start a new reader and count its frames.
# HAM's own threads run at 253 unless its priority ability is denied (then 63).
p=$(pidin -p slm arg | grep slm-codelab | awk "{print \$1}"); [ -n "$p" ] && kill $p; sleep 1
slay -f camwatch; slay -f -s KILL ham
for prio in 10 63 253; do
    slay -f sensor; sleep 1
    sensor -U 521:521 -r /data/share/sensor -c /data/codelab/sensor_codelab.conf </dev/null >/dev/null 2>&1
    waitfor /dev/sensor/camera2 10
    /data/codelab/camwatch 2 >/tmp/old.log 2>&1 & old=$!
    sleep 2; kill -STOP $old; sleep 2
    on -p ${prio}r /bin/kill -9 $old; sleep 0.2
    /data/codelab/camwatch 2 >/tmp/new.log 2>&1 & new=$!
    sleep 4; kill -9 $new
    echo "SIGKILL sent at priority $prio: the next reader printed $(grep -c frame /tmp/new.log) frame lines in 4 s"
done
slog2info | grep 'Failed to define video decode' | tail -n 1 | sed 's/  */ /g'
