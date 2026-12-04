# Dark Souls: Reforged Mobile website

Static bilingual landing page. GitHub Pages: Settings → Pages → Deploy from a branch → main → /docs → Save. No build step.

Serve locally using `python3 -m http.server 8000 --directory docs` (HTTP is required to fetch the binary video parts). Gameplay video is a 37-second H.264 MP4 split into 14 binary parts; `app.js` joins them on demand. The original six screenshots are included. Performance is a developer report; full in-game synchronization is still experimental/in development.

The Android build uses its own assets under `android/app/src/main/assets`. CI skips docs-only changes and checks APK contents against website paths and hashes.
