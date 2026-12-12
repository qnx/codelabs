# Step 7 of the codelab, as root: start HAM with its priority ability denied, then a separate SLM instance that
# runs camwatch and restarts it. (Why the -A: the kill-priority step.)
on -A root,deny,priority /data/codelab/ham </dev/null >/dev/null 2>&1
waitfor /proc/ham 5 && echo "/proc/ham is up"
pidin -p ham -F "%a %b %N %p" | sed -n 1,5p
slm -n /dev/slm-codelab -V /data/codelab/camwatch.slm.xml </dev/null >/data/codelab/slm.out 2>&1 &
sleep 3
pidin -p camwatch arg
echo "HAM entities: $(ls /proc/ham)"
cat /data/codelab/camwatch.log
