# Step 4 of the codelab, as root on the guest: put the files where the sensor service and SLM expect them.
mkdir -p /data/codelab
cd ~qnxuser
mv camwatch ham sensor_codelab.conf camwatch.slm.xml /data/codelab/
mv bed.mov /data/share/sensor/codelab-bed.mov
chown 521:521 /data/share/sensor/codelab-bed.mov
ls -l /data/codelab /data/share/sensor
