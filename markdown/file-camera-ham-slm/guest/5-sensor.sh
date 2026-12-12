# Step 5 of the codelab, as root: restart the Sensor Framework with the codelab config (unit 2 = the clip).
# Same command line as the image's own start-up (/system/etc/startup/post_startup.sh), other -c.
slay -f sensor; sleep 1
sensor -U 521:521 -r /data/share/sensor -c /data/codelab/sensor_codelab.conf </dev/null >/dev/null 2>&1
waitfor /dev/sensor/camera2 10 && ls -l /dev/sensor
pidin -p sensor arg
