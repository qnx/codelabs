#!/usr/bin/env bash
# Convert a clip to the layout of the QNX QSTI sample file_camera movie:
# QuickTime .mov, rawvideo, fourcc "raw ", 32-bit pixels in B,G,R,A byte order.
# The QSTI file camera copies the file's bytes unchanged into CAMERA_FRAMETYPE_BGR8888
# buffers (camera_defs.h = 31, bytes B,G,R,A), which camwatch reads as BGRA.
# Writing real A,R,G,B instead makes a reader see alpha as blue and
# red and green swapped. 640x360 at 15 fps is about 14 MB per second of video.
#   ./make_mov.sh input.mp4 bed.mov
set -euo pipefail
in="$1"; out="$2"; size="${SIZE:-640x360}"
mkdir -p "$(dirname "$out")"
ffmpeg -v error -y -i "$in" -an -vf "scale=${size%x*}:${size#*x},fps=${FPS:-15}" -c:v rawvideo -pix_fmt bgra -tag:v "raw " -f mov "$out"
# ffmpeg ignores -tag:v for bgra and writes the fourcc "BGRA", which the camera service refuses
# ("Failed to create video decode session"). Rewrite the sample description's fourcc to "raw ".
python3 -I - "$out" <<'PY'
import sys
with open(sys.argv[1], "r+b") as f:
    end = f.seek(0, 2)
    start = max(0, end - 65536)          # the moov box, with stsd, is at the end of the file
    f.seek(start)
    tail = f.read()
    stsd = tail.find(b"stsd")
    tag = tail.find(b"BGRA", stsd)
    if stsd < 0 or tag < 0 or tag - stsd > 64:
        sys.exit("sample description with BGRA not found")
    f.seek(start + tag)
    f.write(b"raw ")
PY
ffprobe -v error -show_entries stream=codec_name,codec_tag_string,pix_fmt,width,height,nb_frames -of compact "$out"
