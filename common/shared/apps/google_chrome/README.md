# Google Chrome (preinstalled, APK not included)

Google Chrome in `/product/app/GoogleChrome` of the image, Google's APK byte for byte (its own v3 signature, no
dexpreopt). The APK is not in this repository: Google does not allow redistributing it. Get it yourself and give it
to `a17_3_prep_device.sh`:

    CHROME_APK=/path/to/chrome.apk ./a17_3_prep_device.sh

It copies the APK to `prebuilt/GoogleChrome.apk` in the tree (git ignores it there), and the next `a17_6_build.sh`
puts it into the image. Putting the APK at `prebuilt/GoogleChrome.apk` by hand works too. Without that file
`device.mk` adds nothing and `Android.mk` defines no module: the image is built without Chrome.

The APK must be a standalone arm64 build (the image is 64-bit only) without the Trichrome library: one APK, not a
split set (for example the `arm64-v8a`, `nodpi` variant of `com.android.chrome` on apkmirror). Check it with:

    aapt2 dump badging chrome.apk | grep -E "^package|native-code|uses-static-library"

`native-code: 'arm64-v8a'`, and no `uses-static-library` line (`com.google.android.trichromelibrary`). Its signer
must be Google's Chrome release key, certificate SHA-256
`f0fd6c5b410f25cb25c3b53346c8972fae30f8ee7411df910480ad6b2d60db83`:

    apksigner verify --print-certs chrome.apk | grep SHA-256

Tested: Chrome 159.0.8154.58 (versionCode 815405804, minSdk 29), 294,515,539 bytes, sha256
`67b2fca32fb40227235e1ee0246a74b18b095aae1a9324648bb6f643b9eccd1a`.

The lima GPU (Mali-400, OpenGL ES 2.0) has no ES 3: like WebView, Chrome may fall back to software rendering.
