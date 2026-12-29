# Changelog

## [Unreleased]

## 1.4.0

**Changes to know before the update:**

- A wrong `CC_LOG_LEVEL` ends the start with exit 78. It counted as `info` before. Allowed are `error`, `warn` and `info`, in any case; `debug`, `trace` or `"info "` with a space end the start. An empty value counts as not set.
- `STATE_DIR` is a second name of `CC_STATE_DIR`. It was ignored before and now works. When both are set to different paths, the start ends with exit 78. An empty value of either counts as not set.
- **An output grain that replaces an invalid or missing source grain is sent as valid**, with the last valid corrected picture, for up to `CC_HOLD_MAX_S`. It was flagged invalid before, so readers and mirrors had no picture for it. A reader no longer sees from the flag that a grain was repaired: use `mxl_color_corrector_invalid_grains_total`. Black after `CC_HOLD_MAX_S`, and before the first valid picture, is still flagged invalid.
- `/livez` answers 503 when the media thread of a channel has not moved for 10 s, so an orchestrator restarts a corrector that hangs. A missing source, registry or browser does not change it.
- The image tags `X.Y` and `X` are no longer moved. Use the full version.
- **`master_enable: false` on a sender switches the output off.** It was answered with 200 and ignored before. The output flow leaves the disk until `master_enable` is `true` again, also over a restart. A controller that sends `false` to senders today stops the picture after the update.
- The group hint of the receivers is `CC <n>:Video In`. It was `CC <n>:Video`, the same as the sender's; a role may be there only once in a group. The sender keeps `CC <n>:Video`.
- The device lists a second IS-05 control, `sr-ctrl/v1.2`. v1.1 stays and is the first one.
- IS-05 follows the specification strictly: a PATCH with an unknown or wrong parameter answers 400, the lists `single/senders/` and `single/receivers/` have ids and not objects, and `/staged` and `/active` no longer have the resource's own id.

### Fixed

- NMOS: the AMWA tests IS-04-01, IS-05-01, IS-05-02 and BCP-007-03-01 pass without a failure with IS-05 v1.2. Resources missing before (`/flows/<id>`, `/sources/<id>`, `bulk`, `transporttype`) are there, a resource's `version` changes only when it changes, and the registry has the same data as the Node API.
- Domain and flow ids in capital letters are the same ids: such a source was not found before.
- NMOS: the flow of an earlier format is removed from the registry.
- A state volume that hangs during an NMOS activation no longer stops the channel, and `/livez` stays 200.
- A config import that is refused because of a wrong preset or route no longer changes the channels.

### Added

- Yes/no settings take `true`/`false`, `1`/`0`, `yes`/`no` and `on`/`off` in any case (only lower case before). Other words end the start with exit 78 as before.
- [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md): the software inside the image with its licences, also in the image under `/usr/share/doc/mxl-color-corrector/`.
- IS-05 v1.2, bulk requests and scheduled activations.
- The metric `mxl_color_corrector_sender_enabled{sender}` and the status field `sender_enabled`; the UI shows "output off by NMOS".
- The release workflow builds the image of a tag only after all unit and integration tests of its commit passed.

## 1.3.0

Invalid source grains no longer show an old picture, a slow browser no longer disturbs the output, and a source that moves is found again. No setting was added, removed or got a new default.

**Update from 1.2.5 or older:** with `MXL_CLEANUP_ON_EXIT=true`, stop the old corrector before the new one starts. The old version removes the output domain when it stops, also when the new one already writes into it.

### Changed

- `/readyz` stays 200 when the registry is lost after the node was registered once. To see a lost registry, use the new metric `mxl_color_corrector_nmos_registered`.
- `/readyz` answers JSON (`status`, `nmos_registered`, `timing_trusted`) instead of the text `ok`.
- An output grain without a valid source picture shows the last valid corrected picture. It is still flagged invalid, as before.
- A source that sends only invalid grains for `CC_HOLD_MAX_S` gives black and the state `no_signal`; the state stayed `running` before. When the source was gone before, the time counts from the loss.
- Receiver activation modes other than `activate_immediate` answer 400; they were accepted and ignored before.
- `MXL_CLEANUP_ON_EXIT` keeps the output domain while another process writes a flow in it (log `domain_cleanup_skipped`), when the domain id is not the own one, and when the directory holds another domain.
- A widget says "Connection lost" and is locked while the server does not answer. It showed the old state as if it were current.

### Fixed

- **An invalid or missing source grain no longer puts an old picture on the output.** When a source skips a grain, MXL marks it invalid but leaves an older picture in its place. The corrector copied that picture, uncorrected, and the output jumped back for readers that do not look at the flag.
- **The hold works after an invalid grain.** When the last grain of a source was invalid, the held output was flagged invalid from the start, so readers saw no signal at once instead of the held picture for `CC_HOLD_MAX_S`. The same happened when a gap in the output was filled.
- **A slow browser no longer disturbs the picture.** A control change was sent to slow UI clients while the channel waited for the same lock, which could make output grains late.
- **A source that moves to another directory with the same domain id is found** (origin and mirror on one host). The corrector held the picture for ever. Now it looks every second while nothing is written and takes the directory with the live flow (log `mxl_flow_recreated` with `reason=flow_moved`, counted in `flow_reopens_total`).
- Flow files copied by another tool no longer cause a re-open loop: the same files are opened again only every 2 s. A new flow is still read at once.
- An output domain that was removed while no flow was written is made again before the next flow.
- A malformed request is refused with 400, on the web port and on the NMOS port.
- A config import with a wrong route is refused without clearing the existing routes. A refused receiver PATCH leaves `/staged` as it was.
- The registry shows an activation or a new output format at once, not up to 5 s later.
- A stop with a registry that does not answer takes under 5 s (was 15 to 17 s, more than `SHUTDOWN_TIMEOUT_S`).
- A full state volume no longer destroys `state.json` or `routes.json`.
- `/metrics` has one `# TYPE` line per histogram, not one per channel.

### Added

- Metric `mxl_color_corrector_invalid_grains_total{channel,cause}`: source grains without a picture, `flagged` by the writer or `missing`. The status shows the sum as `invalid_grains`.
- Metrics `mxl_color_corrector_build_info{version,mxl_revision}`, `mxl_color_corrector_timing_trusted` and, with a registry, `mxl_color_corrector_nmos_registered`.
- At the start the corrector checks the host's TAI offset (37 s) and logs `timing_untrusted` when it is wrong.
- [docs/contract-conformance.md](https://github.com/LeeO86/mxl-color-corrector/blob/v1.3.0/docs/contract-conformance.md): how far the corrector meets the media function contract.
- Test tools: `mxl-cc-pattern` has `--grains` and `--stamp`, `mxl-cc-sample` has `--follow`.
- The release workflow checks a tag against the version, the CHANGELOG and the deploy files, never pushes a version twice, and creates the GitHub release.

## 1.2.5

- **Neutral controls with clipping on no longer take the slow path.** With neutral controls (the default) and `clip` `legal` or `extended`, or with `rgb_clip` on, each line ran on the scalar code. That code first checks every sample of the line. When all are in range it copies the line; when even one sample is out of range (super-white, sub-black) it corrects the whole line sample by sample. So the cost depended on the picture: one 1080p frame took 6.6 ms when it was legal and 21.7 ms when each line had one out-of-range sample (one thread, AVX2 level). In production a 1080p50 channel at default settings took 17–20 ms per frame. Now these lines run the SIMD code like any other setting: 1.7 ms in both cases. The output is the same bytes, clip statistics included (the levels are bit-exact with the scalar code; new unit test for neutral controls in every clip mode, with and without `rgb_clip`). Bypass, and neutral controls with `clip` `off`, are still a plain copy of the line (0.6 ms).
- **`mxl_color_corrector_settings_changes_total` counts again.** It stayed 0 since 1.0: nothing called it. It now counts every control change of a channel: patch, bypass, A/B, reset, preset load and config import (a change for all channels counts on each channel).
- Threads have names, so `top -H` and `perf` show them: `cc-ch1`, `cc-ch2`, … (one per channel), `cc-http-accept`, `cc-http` (one per connection) and `cc-nmos` (registration).
- The Compose and Kubernetes examples use the `1.2.5` image. No setting changes.

## 1.2.4

- **A WebSocket client that reads slowly no longer holds up the others.** The status broadcast (every 200 ms) sent to all clients while holding the client list's lock, so a slow client (1 s send timeout) also delayed new and closing WebSocket connections. Now the broadcast sends from a copy of the list, each client has its own send lock (broadcast, pong and greeting no longer interleave on one socket), and a socket is never written after its connection closed. A client that does not keep up is still dropped. Normal HTTP replies get a 2 s send timeout. New lifecycle step with `tests/integration/slow_client.py`.
- The Compose and Kubernetes examples use the `1.2.4` image. No setting changes.

## 1.2.3

- **An interlaced input no longer crashes the corrector.** MXL stores an interlaced flow (`interlace_mode` `interlaced_tff` or `interlaced_bff`) as fields: each grain is one field, half the frame's lines, at twice the declared `grain_rate` (MXL `218ddaa` `FlowParser.cpp`: the rate numerator doubled, the payload `line length × height / 2`, `height / 2` slices). 1.2.2 read and wrote 1080 lines per grain of a 1080i50 input (the house format), and its own output grains were fields as well, so it read and wrote past the end of both grains. Behind mxl-test-player 1.2.1 at `1080i25` it died with SIGSEGV on the first grain (`processV210Scalar` ← `processRows<Avx2>` ← `runChannel`'s `finishGrain`, exit 139), every time. Now a channel reads a field and writes a field:
  - The output flow keeps the input's `interlace_mode` (tff or bff), declared rate and frame height, so MXL gives it the same field grains at the same field rate; output grain index = input grain index, so the field order passes through.
  - Each field is corrected as `height / 2` lines (the correction is per pixel, so a field needs nothing else). The preview shows a field at the frame's aspect.
  - All grain timing is in fields: the hold, the gap fill, the stall threshold and the catch-up (1.2.1 and 1.2.2) run at 50 grains/s for 1080i50.
  - The hold and the gap fill keep the last field of each parity and write each index with the field of its own parity, so a held frame keeps both fields (full vertical resolution, no bobbing). Progressive output still repeats the last grain.
  - Interlaced input stays in whole-grain mode (`fallback_reason` `interlaced`), now one field (20 ms) of delay.
- **A grain that does not match its flow's format is skipped, never read past its end.** Each source grain and each output grain is checked against the declared format (size at least `lines × v210 line length`, slice count = lines), and the flow's grain rate against the declared one. A mismatch (for example a `flow_def.json` re-written after the flow was made) puts the channel in the new state `unsupported`, counts the grain in the new metric `mxl_color_corrector_unsupported_grains_total{channel}` (`unsupported_grains` in the status), and logs `unsupported_grain` with the sizes, at most every 5 s. The channel runs again with the next grain that fits or the next route. A hold that was running when the source came back with a mismatched grain rate goes on, and turns black and invalid after `CC_HOLD_MAX_S` (the state shows `holding` or `no_signal` while it lasts). In slice mode an output grain that does not fit is counted once, not once per slice.
- NMOS: the output flow advertises the input's `interlace_mode` (1.2.2 said `interlaced_tff` for bff too); `grain_rate` stays the frame rate (25/1 for 1080i50), as IS-04 has it. The receiver's caps have two constraint sets: progressive at the eight rates as before, and `interlaced_tff`/`interlaced_bff` at 25/1 and 30000/1001, the interlaced rates MXL allows. `interlaced_psf` is no longer advertised (MXL refuses it).
- Tests: `tests/integration/interlaced.py` (CI): 1080i50 tff and bff from `mxl-cc-pattern --interlace`, which now writes fields (its bottom field's bars run the other way, so the fields can be told apart). The output must declare the same mode at 25/1 and carry 540-line grains at 50/1; even grains must be the first field (top for tff, bottom for bff); a gain must move both fields; the output must run at 50 grains/s with no invalid grain, and hold at 50 grains/s with each held grain the field of its own parity when the writer is killed. A held source replaced by a flow with a mismatched grain rate must keep the hold going and turn `no_signal` after `CC_HOLD_MAX_S`. Two flows whose `flow_def.json` is re-written after creation (to progressive 1080p50: 540-line grains read as 1080; and to progressive 25/1: another grain rate) must leave the channel `unsupported`, counted, still running. Unit tests for the held picture (both fields, by parity; black after the limit), the grain check, the mirrored flow_def, the preview aspect and the NMOS caps; on a real MXL domain, that MXL makes the output flow fields of 540 lines at 50/1 and that 1.2.2's frame view of such a grain does not fit. `mxl-cc-sample` prints `grain_size`, `lines` and `grain_rate` and takes points in grain lines.
- The Compose and Kubernetes examples use the `1.2.3` image. No setting changes.

## 1.2.2

- **A source flow that comes back is opened at once, however long it was missing.** While a source flow is missing, the channel looks every 20 ms at its files: the domain's `domain_def.json`, the flow directory and its data file (inodes, three `stat` calls). When they change and the flow is there, it opens the flow at once. MXL publishes a new flow directory with a rename, so a flow that is back is complete. 1.2.1 looked only after an attempt that found no data file. An attempt that failed with the files half there fell back to the retries, which run every second after 800 ms: an old flow still being deleted, or a domain directory made again with its `domain_def.json` written after the flow. That could add up to 1 s of hold. The slower retries are now left for a flow that is there but does not open.
- **No output grain is left invalid by the corrector.** When the output index moved on by more than one grain, MXL marked every skipped output grain `MXL_GRAIN_FLAG_INVALID`, and readers take that as no signal: the multiviewer flashed `no_signal` and replay dropped the frames. This happened in two places:
  - When the channel fell behind its source by more than half the source's ring, it jumped to the head. The late check in 1.0 and later, which half a 200 ms ring triggers after a 100 ms delay of the channel's thread.
  - When a hold started more than 21 grains after the last output grain (1.2.1; the thread was late, or the old flow was deleted slowly).
  Now a gap before the next output grain is filled with the last output grain, and the hold fills its start gap the same way (`output_gap_filled` with `gap`, `grains` and `ms`, at most every 5 s). One fill writes at most twice the catch-up (42 grains at 50p) and at most 256 MB (12 grains at 2160p), the newest grains. The older grains of a longer gap stay invalid; readers that follow the head never reach them. At 2160p50 with a 10 s output history, a 0.6 s stall of the channel left the newest 12 grains valid, and a fill took 49–142 ms. Found by looping `reopen.py` 20 times with every output jump logged. The first 1.2.2 build skipped output grains 23 times in 9 of 20 runs (16 late jumps, 6 at a hold start, 1 at a resume); the test's invalid-grain check saw it in 1 run (a 22-grain jump at a hold start). 1.2.1 passed 20 of 20 runs of the test, which samples only some windows, but it has the same jumps. This build filled 80 gaps in 20 runs and left no invalid grain. Before the hold limit the source never sent an invalid grain. A source grain flagged invalid is still passed through as it is.
- A route to a flow that is not there yet (the corrector started before its source, or a route to a flow still to come) is opened as soon as the flow shows up in a known domain, rather than after the next backoff step (up to 2 s).
- Test: `reopen.py` also checks for invalid output grains after the first re-create (no grain may be invalid before the hold limit). It keeps the writer away for 2 s; the corrector must read it within 0.15 s of its data file appearing. In the passes with a writer behind the clock, the whole domain directory is removed. The writer then makes it again with `domain_def.json` 300 ms after the flow (`mxl-cc-pattern --late-domain-def`), and the corrector must read within 0.15 s of that file appearing. 1.2.1 fails this. Unit test for the file check (`flowFiles`) on a real MXL domain. `mxl-cc-sample --count-invalid` lists the invalid grains; `CC_REOPEN_PASSES` picks passes of `reopen.py`.
- The Compose and Kubernetes examples use the `1.2.2` image. No setting changes.

## 1.2.1

- **A re-created source flow is re-opened at once.** A writer that restarts (a test player, a gateway) re-creates its flow under the same id with a new data file. 1.2.0 read a grain only once the old flow's head had reached it, and that head no longer moved, so the channel never saw MXL's `MXL_ERR_FLOW_INVALID` and its output stood until an IS-05 disable and enable (in a test production on 2026-10-15 the corrector's output froze for about 2 minutes: the multiviewer input showed `no_signal`, and the replay camera fed from it stopped recording). Now a channel re-opens the source when a read returns `MXL_ERR_FLOW_INVALID`, or when the head has stood for two grain periods and the flow's data file is gone or replaced. It tries at once, then after 100, 200 and 500 ms and every second while the flow is missing, and it opens the flow as soon as its file is back (checked every 20 ms). No IS-05 activation is needed. In the integration test the channel reads the new flow 0.06–0.11 s after the writer starts again, both at once and after a 1 s gap; 1.2.0 never read it.
- **The output holds while the source is gone or stalled.** The channel repeats its last output grain at the grain rate. The status, the UI and `mxl_color_corrector_channel_state` show the new state `holding` (source gone or stalled). A writer killed with its flow left behind counts as stalled after ten grain periods (at least 250 ms) without a write (log `mxl_source_stalled`). A writer that pauses for less and then catches up loses no grain. The held grains keep the output's own timing against the grain clock, so a source that indexes behind the clock (a gateway indexing by capture time) or ahead of it comes back right after them. Output indices only go up (MXL refuses a grain at or below the last one committed). When the hold starts it fills in the time since the last output grain, so no grain is flagged invalid before the limit; a hole right after the resume gets the held picture too. A source that comes back a little later than the held grains (up to the stall threshold plus 8 grains) is waited for (log `mxl_flow_resume_waiting` with `lag_grains`), and the output pauses for the difference. A source further behind, such as a writer indexing by UTC 37 s behind TAI, would never catch up, so the output flow is made again in its timing (log `mxl_output_recreated` with `lag_grains`, same flow id). In the lab behind mxl-test-player 1.1.0 (polled every 70 ms), the output head never went back. It stood still at most 0.11 s across a graceful stop and start (1 s gap), and 0.20 s across a SIGKILL restart (the 250 ms stall threshold; 1.9 s before any stall hold). Behind a pattern writer 12 grains behind the clock, it stood still at most 0.11 s when the writer was re-created. No output grain was refused.
- A grain the source never finished or never wrote is skipped once the head is past it. Before, the channel waited on it until the head was half a ring ahead (about 0.45 s with a 1 s history). That hit every re-open in whole-grain mode, which reads one grain behind the head and so started one grain before the new flow's first. It also hit a brand-new flow with a single grain. In the lab, whole-grain mode behind mxl-test-player 1.1.0 took 0.42 s from the player's first grain to the corrector's first grain without this. With it, the corrector's first grain came within the same 70 ms poll in which the new flow appeared.
- Each channel reads its source on an MXL instance of its own, made again when the route's domain changes or the domain directory is made again. MXL hands out the same reader for a flow id while anyone holds it on an instance, so on the shared instance of 1.2.0 a channel could get a stale reader back while another channel read the same flow.
- **New setting `CC_HOLD_MAX_S`** (default `10`; `0` holds forever). After that long, the held picture turns black and its grains carry `MXL_GRAIN_FLAG_INVALID`. The new state is `no_signal` (log `mxl_hold_expired`); in the lab, 10.06 s after the source went away. The output keeps its grain rate. The multiviewer treats invalid grains as missing and raises `no_signal`, replay does not record them, and other readers see black. The corrector carries no audio.
- An output grain that cannot be written no longer closes and re-opens the reader at once. The channel logs `output grain write failed`, waits 20 ms and re-syncs. This was a busy loop in the first build of this branch: a source 8 or more grains behind the clock made it resume below its held grains, and MXL refused the grain.
- New metric `mxl_color_corrector_flow_reopens_total{channel}` (also `flow_reopens` in the status and a column in Status). New logs `mxl_source_stalled`, `mxl_flow_recreated` (`reason=flow_invalid|flow_replaced`), `mxl_reader_error` (`reason=read_error`, any other failed read; re-opened the same way), `mxl_flow_reopen_failed` (first failed attempt), `mxl_flow_reopened` (`attempts`, `after_ms`), `mxl_flow_resume_waiting` (`lag_grains`), `mxl_output_recreated` (`lag_grains`), `mxl_flow_resumed` (`after_ms`, `held_grains`) and `mxl_hold_expired`.
- Tests:
  - `unit-tests-mxl` on a real MXL domain in a temporary directory: a flow deleted and re-created at once, after a gap and before its first grain; a domain directory made again; a stale reader held by another channel; the schedule.
  - `test_hold.cpp`: held timing, resume never at or below the held grains (with a source 12 grains behind the clock and 20 000 random cases), the limit, black.
  - `tests/integration/reopen.py`: the binary with a paced pattern writer, on the clock and 12 grains behind it, in slice and whole-grain mode. The writer is stopped and started again, killed and started again, and kept away past the limit. Then it is replaced by a writer 37 s behind the clock. No output grain may be flagged invalid before the limit. The first build of this branch fails it with the lagging writer.
  - `mxl-cc-pattern --paced 1 --lag-grains N` writes each grain at its time, N grains behind the clock; `mxl-cc-sample` prints the grain's flags and counts invalid grains (`--count-invalid N`).
- The Compose and Kubernetes examples use the `1.2.1` image.

## 1.2.0

AVX-512 at run time and cheaper clip statistics. The output is byte for byte the same as 1.1.1's; nothing to configure.

- **AVX-512 at run time.** The colour processing has AVX-512 code on 512-bit registers (`avx512`) and on 256-bit registers (`avx512vl`) next to AVX2 and the scalar reference, chosen at start from cpuid and the OS's saved register state; the image stays plain x86-64. New setting `CC_SIMD` (`auto`, `avx512`, `avx512vl`, `avx2`, `scalar`; default `auto`): `avx512` on Ice Lake and later Xeons, Zen 4 and Zen 5, `avx2` on Skylake-SP and Cascade Lake (the 512-bit frequency licence slows the core's other hyperthread by 3.4–4 %) and on CPUs without AVX-512. A level the CPU lacks falls back with a warning. The level is in the start log, in the status (`simd`) and in the metric `mxl_color_corrector_simd_level{level}`. Every level is bit-exact with the scalar path, clip statistics included (unit tests on every width, edge codes, padding bits and strides; in CI also under Intel SDE as Haswell, Skylake-SP and Ice Lake).
- **Less CPU on every level.** The clip statistics (the clipped-samples ratio) cost the AVX2 path a third of its time: the odd sample's chroma rows were computed again in full. Now the rows share the chroma pair's part, the odd chroma is computed only for the count, and the count is a lane counter per line (a mask popcount with AVX-512); the scalar path counts per line instead of per pixel through a pointer. The gamut clip's inside test uses 16-bit multiplies. Lab Xeon Gold 6136, 2 × 1080p50 bars: 0.199 → 0.166 cores per channel with RGB gamut clip off and 0.841 → 0.725 with it on (`avx2`); `avx512` there: 0.135 and 0.435. Numbers per CPU in `docs/performance.md`.
- `mxl-cc-bench` measures one case per call (`run <level> <matrix|rgb> <camera|bench> <height> <frames> <stats> <seconds> [fps]`) and prints every level this CPU has (`table`).
- The Compose and Kubernetes examples use the `1.2.0` image.

## 1.1.1

- The image's `org.opencontainers.image.version` label is the release version (1.1.0 showed `24.04`, inherited from the Ubuntu base image); untagged builds carry `git-<sha>`. No code change.

## 1.1.0

- **Ranges.** White colour (R, G, B gain trims) ±20 % → ±100 %, black colour (R, G, B pedestal trims) ±5 % → ±100 %, pedestal ±10 % → ±100 %, brightness ±20 % → ±100 %, in the API validation, the UI and the specification. Gain and saturation stay 0–200 %, the wheels ±1. Every corner of the new ranges fits the 32-bit AVX2 path (largest lane sum 1.64·10⁹ of 2.15·10⁹), stays within 1 LSB of the double-precision reference and is legal with `clip=legal` (unit tests over all 1024 corners).
- **RGB pots** as the alternative to the colour wheels, per correction section and kept in the browser: a fader per R, G, B with − and + buttons for 0.1 % steps (held, they repeat), an exact value and a reset; mouse, keyboard and touch. The wheel and the pots set the same trims and show each other's changes: a wheel sets the trims' tint and keeps their luma part (it no longer drops a level set with R = G = B), the wheel position is read back from the trims (a pure luma offset no longer moves the dot), and a tint beyond the wheel's ±20 % / ±5 % reach sits on the marked rim. Numeric trims win over a wheel in the same patch, so a state file, preset or import keeps its trims exactly (1.0 rebuilt them from the stored wheel position and lost the luma part on restart). A trim object may carry one channel only.
- **Web UI** in the look of the other LeeO86 media functions (mxl-webrtc-monitor, mxl-replay, mxl-multiviewer, mxl-srt-gateway, mxl-test-player): header with label, state, bypass and registration pills and the version; banners for a lost API, lost live updates and failed actions; tabs with their own address (Overview, Channel, NMOS, Status, Settings); light and dark theme. Every function stays and more are reachable: the preset list with recall and delete, per-control reset, IS-05 disable, the probes and `/metrics` counters (Status), every setting with its origin plus export and import (Settings). The colour wheel's hues now lie where the correction goes (red right, blue down; 1.0 drew red at the top). Reset asks for a second press.
- **Widgets** for operator screens, the contract of mxl-webrtc-monitor 1.3.0 and mxl-replay 1.4.0: `GET /widgets` (CORS for the `WIDGET_FRAME_ANCESTORS` origins, GET only), `/widget/controls?channel=<n>` (wheels or RGB pots, gain, pedestal, brightness, saturation; 480×360) and `/widget/bypass?channel=<n>` (bypass, A/B, reset; 260×110), with `theme=dark|light|transparent`, `Content-Security-Policy: frame-ancestors` and no `X-Frame-Options`, posting `widget-ready` and `widget-size`. New setting `WIDGET_FRAME_ANCESTORS` (default `'self'`).
- API additions: `GET /api/v1/config` (every setting with value and `source`), `version`, `mxl_revision` and `label` in the status. Preset names in paths are percent-decoded (a name with a space can be recalled and deleted).
- No video previews: the pictures are JPEG thumbnails, so the platform's preview contract (`PREVIEW_*`) does not apply.

### Fixes

- A WebSocket client that went away without a close frame (a closed laptop, a killed browser, a dropped network) could stop the web server answering: the broadcast closed its socket while the client's thread kept reading the number, took the requests of the next connection that got it, and spun on a core. The broadcast now only shuts the socket down and the client's thread closes it; a client that does not take a status message within 1 s is dropped. Unit test.
- The NMOS page's activation form sent IS-05 to `WEB_PORT`, where it was not served unless `NMOS_PORT` was the same port. The IS-04 and IS-05 APIs now answer on `WEB_PORT` too.
- Typing a value into a field no longer gets overwritten by the next status push.

## 1.0.5

- A new output `domain_def.json` carries `description` and `tags`, as BCP-007-03 requires (`id`, `label`, `description`, `tags`). The corrector wrote only `id` and `label`, and mxl-st2110-gateway 1.0.2 skipped such domains. An existing file is still not rewritten. The integration test checks the four fields.

## 1.0.4

RGB gamut clip takes less CPU; the matrix path and all settings are unchanged. Lab host (2× Xeon Gold 6136), 4 channels of 1080p50 test-player bars with gain 1.1, saturation 1.2, pedestal 0.01: 1.89 → 1.33 cores with RGB gamut clip on, 0.79 cores off (unchanged). Bars sit on the faces of the RGB cube, the worst case; pictures mostly inside the cube gain more.

- Pixels clearly inside the RGB cube skip the exact double-precision test: a 32-bit fixed-point R′G′B′ estimate, with a margin larger than its rounding error, shows that the exact test would leave them alone. AVX2 only, eight pixels at a time; the result is the same.
- The Y′CbCr ↔ R′G′B′ conversions multiply by reciprocals instead of dividing, in the scalar reference and the AVX2 path alike (a vector division costs about as much as 16 multiplications). Codes can differ from 1.0.3 by one where the double-precision result lay within a rounding step of .5; the AVX2 path stays bit-exact with the scalar reference.

## 1.0.3

- The NMOS node lists `interfaces` (empty), which the IS-04 v1.3 node schema requires. An nmos-cpp registry rejected the node ("schema validation failed"), then the device, source, flow, sender and receiver ("unknown parent"), so `/readyz` never turned 200 against a real registry and nothing could be connected. Found on the lab host with the platform's registry; the integration test's registry stand-in did not validate. With the field, all resources register.

## 1.0.2

- The NMOS device lists its IS-05 control (`urn:x-nmos:control:sr-ctrl/v1.1`, href `http://NMOS_HOST_ADDRESS:NMOS_PORT/x-nmos/connection/v1.1/`). It registered `"controls": []`, so a controller that finds the Connection API through the device (the platform's production-up and production-down, nmos-crosspoint) could not connect or disable the receivers.

## 1.0.1

- The whole v210 path runs in AVX2: eight 6-pixel groups at a time through a transposed block (unpack, 32-bit fixed-point matrix, clamp, pack). A 1080p50 frame takes 0.7 ms instead of 14 ms on a CI runner; on the lab's Xeon Gold 6136, 1.0.0 needed 27 ms and missed real time. Bit-exact with the scalar reference ([docs/performance.md](docs/performance.md)).
- RGB gamut clip runs in AVX2 as well (double precision, same operations and rounding as the scalar path): 11.8 ms instead of 52.6 ms per 1080p50 frame, so it keeps real time on one core.
- `clipped_ratio` counted chroma clipping only on even samples on AVX2 CPUs and on every sample on the scalar path; both now count like the scalar reference.
- CI runs `mxl-cc-bench` for the change and for `main` on the same runner.

## 1.0.0

Stable settings, APIs and shutdown behaviour for the MXL PoC platform.

- Announce `NMOS_HOST_ADDRESS` (an IP literal) on the IS-04 href and API endpoints. `HOST_ID` remains a label, and an address alias only when its value is already an IP literal. A hostname is no longer announced.
- `NMOS_LABEL` and `NMOS_TAGS` set the node label, the device label prefix, and the node/device tags. Group hints are unchanged.
- `NMOS_QUERY_ADDRESS` and `NMOS_QUERY_PORT` (default: registry address and registry port + 1). `/readyz` stays 503 until the Query API shows the node when a registry is configured.
- `MXL_HISTORY_DURATION_NS` is written once into a new output domain. An existing `domain_def.json` with a different id is not overwritten. Input domains are opened read-only.
- SIGTERM deletes the registry node and, when `MXL_CLEANUP_ON_EXIT=true`, removes this function's output domain. `SHUTDOWN_TIMEOUT_S` defaults to 10. Exit code 143.
- Active IS-05 routes are stored under `CC_STATE_DIR` and restored on startup. `master_enable: false` stops reading.
- `GET /api/v1/config/export` and `POST /api/v1/config/import` cover channels, presets and routes. The settings object in the export is informational; ports and identity still come from the environment. This function has no secrets.
- Container tags: `git-<sha7>` and `nightly-dev` on `main`; `X.Y.Z`, `X.Y` and `X` on `vX.Y.Z`. The image runs as uid 1000.

## 0.1.0

Initial live colour corrector: slice-progressive v210 correction, operator controls, IS-04/IS-05 node, and the admin UI.
