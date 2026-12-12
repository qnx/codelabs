# Step 11 of the codelab, as root: stop the codelab's SLM instance first (or it restarts camwatch), then the
# reader, then HAM and its guardian (the second ham process, "ham -g"), both with SIGKILL.
# Only the instance named /dev/slm-codelab; the image's own slm keeps running.
p=$(pidin -p slm arg | grep slm-codelab | awk "{print \$1}"); [ -n "$p" ] && kill $p
sleep 1
slay -f camwatch
slay -f -s KILL ham
pidin -p camwatch arg; pidin -p ham arg
