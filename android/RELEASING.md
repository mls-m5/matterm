# Releasing matterm, and F-Droid

A release is a tag `vX.Y.Z`. `.github/workflows/release.yml` then builds, on GitHub:

1. `matmux` and `matterm-daemon` for Linux x86_64, static, and `SHA256SUMS`;
2. the Android app (`tools/android/build-apk.sh --release`), with those two programs inside, signed
   with the release key;
3. a GitHub release with all of them (the phone app downloads the two programs from it onto a
   computer when an APK carries none, `src/mobile/remotescript.h`);
4. matterm's own F-Droid repository, kept on the branch `fdroid-repo` and published by
   `pages.yml` beside the browser demo: `https://mls-m5.github.io/matterm/fdroid/repo`.

The official F-Droid builds the same tag from source with its own recipe
(`android/fdroid/io.github.mls_m5.matterm.yml`) and signs with its own key.

## Once: the release key

The key signs the APKs of matterm's own repository and its index. Keep the keystore and its
password safe and outside the repository: an APK signed with another key cannot update one
already installed.

```sh
keytool -genkeypair -keystore matterm-release.keystore -alias matterm \
    -keyalg RSA -keysize 4096 -validity 10000 -dname "CN=matterm"
base64 -w0 matterm-release.keystore > matterm-release.keystore.b64
```

In the repository on GitHub: Settings, Secrets and variables, Actions:

- secret `MATTERM_KEYSTORE_BASE64`: the contents of `matterm-release.keystore.b64` (then delete
  that file);
- secret `MATTERM_KEYSTORE_PASSWORD`: the keystore's password (the key's is the same);
- variable `MATTERM_KEY_ALIAS`: `matterm` (the default when unset).

Pages is already set to "GitHub Actions" for the demo; the F-Droid repository goes on the same site.

## Each release

```sh
tools/release.sh 0.2.0          # VERSION and the manifest's versionName/versionCode
git commit -am "Release 0.2.0"
git tag v0.2.0
git push origin main v0.2.0     # the tag starts the release workflow
```

Add `fastlane/metadata/android/en-US/changelogs/<versionCode>.txt` (what changed, short) before the
commit. The versionCode is major·1000000 + minor·1000 + patch (0.2.0: 2000; above the commit counts that builds before 0.1.0 had).

## Adding matterm's own repository on the phone

In the F-Droid app: Settings, Repositories, +, and the address
`https://mls-m5.github.io/matterm/fdroid/repo`. F-Droid shows the key's fingerprint; it is the
release keystore's:

```sh
keytool -list -v -keystore matterm-release.keystore -alias matterm | grep SHA256
```

## Sending it to the official F-Droid

1. On gitlab.com: an account, then fork `fdroid/fdroiddata`.
2. In the fork: add `metadata/io.github.mls_m5.matterm.yml` (a copy of
   `android/fdroid/io.github.mls_m5.matterm.yml`, with `versionName`, `versionCode` and `commit` of
   the tag).
3. A merge request to `fdroid/fdroiddata`, with their template filled in. Their CI builds it; the
   reviewers may ask about things (the Linux programs inside the APK are built from this source by
   the recipe, which is what they need to know).
4. After that, `UpdateCheckMode: Tags` picks up new tags by itself.

What the recipe needs from the source tree: the submodules (`submodules: true`: lib/android and
the small libraries in lib/), `cmake g++ libsodium-dev python3` (for the Linux programs), SDK
platform 35 and build-tools 35.0.0, NDK r28c. Nothing is downloaded during the build, and SDL's
unused Gradle wrapper (the only prebuilt file in the tree) is deleted by `scandelete`.

## Checked here, and not

- `fdroid lint` passes the recipe; `fdroid rewritemeta` wrote it in F-Droid's own layout.
- The build the recipe runs (`build-apk.sh --release --unsigned`) works from a fresh clone with its
  submodules.
- Not run yet: the release workflow on GitHub, and `fdroid update` with the APK (Debian's
  fdroidserver 2.2.1 cannot read resources from build-tools 35; the workflow installs a current one).
