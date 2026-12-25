#!/bin/bash
# MSYS2/Git Bash. Usage: run_tests.sh <work dir> <Noita dir> [name ...]; needs i686 gcc on PATH (or C:\msys64\mingw32\bin)
set -e
export PATH=/c/msys64/mingw32/bin:$PATH
here="$(cd "$(dirname "$0")" && pwd)"; work="$1"; noita="$2"; shift 2
mkdir -p "$work"; cd "$work"
mod="$here/../.."
cp "$mod/native/capture.dll" "$noita/SDL2.dll" .
gcc -O2 -msse2 -o harness.exe "$here/harness.c" capture.dll SDL2.dll -lopengl32 -lwinmm
gcc -O2 -msse2 -o check.exe "$here/check.c"
one() { # name mode seconds winw winh lag f10 outw outh stride
	local d="$work/$1"; mkdir -p "$d"; rm -rf "$d/out"; [ -f "$d/ffmpeg.exe" ] || ln "$work/ffmpeg.exe" "$d/ffmpeg.exe" 2>/dev/null || cp "$mod/ffmpeg.exe" "$d/"
	echo "== $1"
	./harness.exe "$(cygpath -w "$d")" $2 $3 $4 $5 $6 $7 || echo "  HARNESS FAILED, exit code $?"
	grep -hE 'perf:|CRASH|failed|editor: open|export:|still being|stands still|dead' "$d/out/capture_log.txt" | sed 's/^/  /' | cut -c1-330
	for f in "$d"/out/shot_*.bmp; do [ -f "$f" ] || continue
		"$mod/ffmpeg.exe" -loglevel error -i "$(cygpath -w "$f")" -vf "crop=iw*2/3:ih*2/3:iw/24:ih*156/1080" -f rawvideo -pix_fmt bgr24 - | ./check.exe $(($4 * 2 / 3)) $(($5 * 2 / 3)) 1 1 | sed "s/^/  editor picture:/" || true
	done
	for f in "$d"/out/clips/*.mp4; do [ -f "$f" ] || continue
		echo "  $(basename "$f")"; local ov=1; case "$f" in */rec_*) ov=0;; esac
		"$mod/ffmpeg.exe" -loglevel error -i "$(cygpath -w "$f")" -f rawvideo -pix_fmt bgr24 - | ./check.exe $8 $9 ${10} $ov || echo "  CHECK FAILED"
	done
}
[ -f ffmpeg.exe ] || cp "$mod/ffmpeg.exe" .
[ $# -gt 0 ] || set -- 1080p60 1080p30 720p60 270p30 off lag f10 small nopersist dense
run() { case $1 in
	1080p60) one $1 1080p60 7 1920 1080 0 0 1920 1080 1;;
	1080p30) one $1 1080p30 7 1920 1080 0 0 1920 1080 2;;
	720p60)  one $1 720p60 7 1920 1080 0 0 1280 720 1;;
	270p30)  one $1 270p30 7 1920 1080 0 0 480 270 2;;
	off)     NC_EDIT=12 one $1 off 7 1920 1080 0 0 1280 720 1;;
	lag)     one $1 1080p60 7 1920 1080 1 0 1920 1080 1;;
	f10)     NC_EDIT=12 one $1 1080p60 10 1920 1080 0 1 1920 1080 1;;
	small)   one $1 1080p60 7 1280 720 0 0 1920 1080 1;;
	nopersist) NC_NO_PERSISTENT=1 one $1 1080p60 7 1920 1080 0 0 1920 1080 1;;
	dense)   NC_CROWD=1000 NC_WHOLE=1 NC_EDIT=22 one $1 1080p60 26 1920 1080 0 0 1920 1080 1;;
esac; }
for t in "$@"; do
	while [ "$(jobs -rp | wc -l)" -ge "${JOBS:-3}" ]; do sleep 0.3; done
	run "$t" > "log_$t.txt" 2>&1 &
done
wait
for t in "$@"; do cat "log_$t.txt"; done
