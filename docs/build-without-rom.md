# Building without the ROM

The runner is not what needs the ROM directly: the **banks** are. `dq9.nds` is
unpacked into `assets/YDQP/`, the recompiler turns it into about 1 GB of C, and
only then does the runner link. There is no ROM-free path to a runnable build,
and the ROM cannot be committed or redistributed for copyright reasons.

That leaves two separate problems, handled differently:

* a **fork or contributor without the ROM** cannot build binaries, and must not
  have a red CI because of it;
* the hook sources change most often, and they can be compiled without the
  ROM, so that part is still checked everywhere.

## Why "Fetch the ROM" fails on a fork

`.github/workflows/_build.yml` takes the ROM from a release of a private
repository:

| kind | name | meaning |
|---|---|---|
| variable | `ASSETS_REPO` | `owner/repo` holding the ROM release |
| variable | `ASSETS_RELEASE` | tag of that release (empty = latest) |
| secret | `ASSETS_TOKEN` | token with read access to that repository |
| secret | `SUBMODULES_TOKEN` | only needed if a submodule is private |

GitHub does **not** copy repository variables or secrets into a fork, and
secrets are not exposed to pull requests from forks either. Upstream keeps
those three in a private assets repository; no public repository with the ROM
exists to borrow. A fork therefore reaches the ROM step with an empty
`ASSETS_REPO`, and before the preflight job below, that failed every platform
leg with a bare `gh` error.

## What CI does now

`_build.yml` has three jobs:

* **preflight** — prints one warning and sets `can_build=false` when
  `ASSETS_REPO` is unset, or when `ASSETS_TOKEN` cannot read that release. The
  platform legs are then *skipped*, not failed.
* **legs** — expands the `platforms` input into the matrix and rejects an
  unknown name instead of silently building nothing.
* **build** — the real legs, unchanged, but they only run when preflight found
  the assets.

`ci.yml` asks for the two platforms developed against, and adds a **verify**
job that runs on every push and pull request, fork or not:

```bash
python3 scripts/check-hooks.py                              # every hook, no ROM
cmake -S . -B build/cfg -G Ninja && cmake --build build/cfg --target dq9_layout_math_test
ctest --test-dir build/cfg -R dq9_layout_math               # composition arithmetic
python3 -m unittest discover -s tests -p 'test_*.py'        # baseline harness
```

Releases and nightlies keep `platforms: all` (the default), so nothing about
publishing changes.

### Enabling full builds in your own repository

1. Create a **private** repository (for example `you/dq9-assets`) and upload
   `dq9.nds` as a release asset named exactly `dq9.nds`. Its SHA-1 must be
   `ff761d349709f329c8ac4bd0023fdce21861e8a1`; the workflow checks it and
   deletes a mismatch.

   Check the dump before you upload it: only the Europe image builds, because
   `tools/prepare_dq9.py` refuses every other ROM.

   | dump | game code | SHA-1 | use |
   |---|---|---|---|
   | Europe | `YDQP` | `ff761d349709f329c8ac4bd0023fdce21861e8a1` | builds |
   | USA | `YDQE` | `c7c3014c237900c8281289b8bc76a781969b6278` | runs only, on a build made from the Europe ROM |
   | Japan | `YDQJ` | `4b219246c06343ad56cedfb183ea3bd737776eda` | runs only (experimental) |

   ```bash
   sha1sum dq9.nds
   ```

   The asset must be the raw `.nds`: the fetch step asks for `dq9.nds` and
   decompresses nothing, so run `zstd -d dq9.nds.zst` first.
2. Create a fine-grained token with `Contents: read` on that repository only,
   and add it as the `ASSETS_TOKEN` secret of the project repository. The
   workflow reads that name only: a secret called `PAT` or `GITHUB_TOKEN` is
   not used.
3. Settings → Secrets and variables → Actions → **Variables**:
   `ASSETS_REPO=you/dq9-assets`, `ASSETS_RELEASE=<tag of that release>`
   (or leave `ASSETS_RELEASE` empty for the latest one).
4. Optional: `ANDROID_BUILD=true` turns the android-arm64 leg on, and
   `DQ9_KEYSTORE_BASE64`, `DQ9_KEYSTORE_PASSWORD`, `DQ9_KEY_ALIAS`,
   `DQ9_KEY_PASSWORD` let the APK be signed with the sideload key so it
   installs over an existing one. Without the keystore the APK is debug-signed.

The ROM file is cached by the workflow (`dq9-rom-v1`), so the release is read
about once per cache lifetime, not on every run.

Steps 1–3 from a terminal, where `dq9.nds` is the file you own:

```bash
# 1. a private home for the ROM
gh repo create you/dq9-assets --private --description "DQ9 build assets"
gh release create roms dq9.nds --repo you/dq9-assets --title "DQ9 ROM"

# 2. a fine-grained token with Contents: read on you/dq9-assets,
#    added as a secret (it is read from stdin, never from the command line)
gh secret set ASSETS_TOKEN --repo you/DQ9Recompiled

# 3. the two variables the workflow reads
gh variable set ASSETS_REPO --repo you/DQ9Recompiled --body you/dq9-assets
gh variable set ASSETS_RELEASE --repo you/DQ9Recompiled --body roms

# optional: turn the android-arm64 leg on
gh variable set ANDROID_BUILD --repo you/DQ9Recompiled --body true
```

Then re-run the CI workflow: `preflight` switches `can_build` to true and the
legs build normally. Check with
`gh run list --repo you/DQ9Recompiled --limit 3`.

## Building locally

### Submodules without SSH keys

The framework declares one of its own submodules with an SSH URL
(`ext/ndsrecomp/external/arm-recomp-core`), which a plain
`git submodule update --init --recursive` cannot clone without a key. Use:

```bash
python3 scripts/init-submodules.py
```

It runs the same update with `url.https://github.com/.insteadOf=git@github.com:`,
so every GitHub submodule is cloned over https. No global git configuration is
touched.

### Linux x64

```bash
python3 scripts/init-submodules.py
python3 scripts/build.py --release          # unpacks dq9.nds, generates banks, builds
./DQ9Recompiled
```

`--jobs` sizes itself to the machine (`min(CPUs, 1 + RAM/1.6 GiB)`); the bank
compile is about 1 GB of C and each compiler frontend needs a lot of memory.
Install `sccache` or `ccache` to keep objects between rebuilds.

### Android arm64

The banks are generated on the host; only the runner is cross-compiled. The
steps are the ones the android-arm64 leg of `_build.yml` runs:

```bash
python3 scripts/init-submodules.py
python3 scripts/build.py --release --banks-only          # host-banked
export ANDROID_NDK_HOME="$ANDROID_HOME/ndk/27.0.12077973"
cmake -G Ninja -S ext/ndsrecomp/runner -B build-android \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=28 \
  -DSDL3_DIR=<SDL3 for Android, built as the workflow does> \
  -DNDS_BOOTSTRAP_FIRMWARE=ON \
  -DNDS_TITLE_BANK_DIR="$PWD/generated/recomp" \
  -DNDS_TITLE_ROM_SHA1=ff761d349709f329c8ac4bd0023fdce21861e8a1 \
  -DNDS_TITLE_CONFIG="$PWD/game.toml" \
  -DNDS_INTERPRETER=OFF -DNDS_RETAIL_BIOS_BANKS=OFF -DNDS_EMBED_DUMPS_DIR= \
  "-DNDS_TITLE_HOOK_SOURCES=$(ls "$PWD"/src/hooks/*.cpp | sort | paste -sd ';' -)"
cmake --build build-android --parallel --target nds_runner
```

Then stage `libnds_runner.so` and `libSDL3.so` into
`android/app/jniLibs/arm64-v8a/`, run `python3 scripts/gen-android-icon.py`
(the launcher icon comes from the ROM's banner), and build the APK with
`cd android && gradle assembleRelease`.

## What the ROM-free checks do and do not prove

They are compile-and-arithmetic checks only:

* every hook compiles against the real framework headers, with the generated
  text, map-name (empty without a ROM) and Japanese-plan (empty) headers in
  place;
* the second-screen composition arithmetic is bit-identical to its reference
  over the whole input space;
* the measurement harness keeps its leg validity, A/B gate and aggregates.

They do **not** prove guest-visible behaviour: no hook runs, no framebuffer is
compared, no frame is timed. Semantic changes to a hook — what it writes, when
it fires, which tier a write takes — still need a build on a machine that has
the ROM, plus a capture comparison.

## Legal note

`dq9.nds` is a commercial game. Keep it in a private repository that only you
can read, as a personal backup, and never put it in a public repository, a CI
artifact, a cache shared with others, or a release.
