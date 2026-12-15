# Video demo

A video player and two clips for the VCU decoder (`c2.vcu.avc.decoder`, `c2.vcu.hevc.decoder`, `../codec2_v4l2`).

| What | Where in the image |
|---|---|
| [Next Player](https://github.com/anilbeesetti/nextplayer) 0.21.0 (GPL-3.0, release APK, arm64) | `/product/app/NextPlayer`, in the app drawer |
| `BigBuckBunny_H264_720p30.mp4` (H.264 High, 8-bit 4:2:0, 10 s, 5 MB, AAC stereo) | `/product/media/demo_video`, `Movies/Demo` |
| `BigBuckBunny_HEVC_1080p30.mp4` (HEVC Main, 8-bit 4:2:0, 10 s, 5 MB, AAC stereo) | `/product/media/demo_video`, `Movies/Demo` |

`DemoClips` (`democlips/`) copies the clips to `Movies/Demo` once, after the first boot: players list the media store,
not `/product`.

The clips are our own cuts (`clips/`). The player is the unmodified release APK in `prebuilt/` (source: see
`LICENSES.txt`); `prebuilt/fetch.list` has its URL and sha256, and `a17_3_prep_device.sh` downloads it only when the
file in `prebuilt/` is missing or differs. `DEMO_VIDEO=0 a17_3_prep_device.sh` builds without the demo. New player
version: replace the APK, change its line in `fetch.list`, and the version in `LICENSES.txt` and here.

Play a clip from adb (and see which decoder runs):

    adb shell am start -a android.intent.action.VIEW -t video/mp4 -d file:///sdcard/Movies/Demo/BigBuckBunny_H264_720p30.mp4 dev.anilbeesetti.nextplayer
    adb shell "dumpsys media.resource_manager | grep -A3 c2"

Licences: `LICENSES.txt` (also in the image).
