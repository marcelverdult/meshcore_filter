# Releasing Firmware

GitHub Actions is set up to automatically build and release firmware.

It will automatically build firmware when one of the following tag formats are pushed.

- `companion-v1.0.0`
- `repeater-v1.0.0`
- `room-server-v1.0.0`

> NOTE: replace `v1.0.0` with the version you want to release as.

- You can push one, or more tags on the same commit, and they will all build separately.
- Once the firmware has been built, a new (draft) GitHub Release will be created.
- You will need to update the release notes, and publish it.

## Filter releases (this fork)

`.github/workflows/release-filter.yml` builds every repeater env of the fork: the plain repeaters, the
`_bridge_espnow` and `_bridge_rs232` variants and the other variants such as `_ethernet`. Envs that end in `_`
are disabled upstream and are skipped. The envs run in chunks of eight per platform, up to 20 chunks at once.

- Push a tag like `repeater-v1.20.0-filter1`. The workflow builds the commit of the tag and uploads every
  file (ESP32 `.bin` and `-merged.bin`, nRF52 `.uf2` and the DFU `.zip` for updates over the air, RP2040 and
  STM32 files) plus `SHA256SUMS` to the release of that tag. If there is no release yet, it creates a draft.
- The job summary lists the envs that failed to build. Their files are missing from the release.
- To add files to an existing release, run the workflow by hand with the tag. `only_missing` builds only the
  envs that have no file in the release yet, `ref` builds another commit (for example `main` with a build
  fix), `envs` limits the run to the given envs. `SHA256SUMS` is written again over all files of the release.
- The upstream workflows `build-*-firmwares.yml` only run in `meshcore-dev/MeshCore`.
