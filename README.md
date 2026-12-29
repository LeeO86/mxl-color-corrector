# mxl-color-corrector

Live colour correction for MXL `video/v210` flows. Each channel reads one video flow and writes one corrected flow. White and black balance, master gain and pedestal, brightness and saturation are one affine 3×4 matrix in Y′CbCr, applied slice by slice. The web UI has colour wheels or RGB pots per correction section, and operator screens can frame the `controls` and `bypass` widgets.

Part of [mxl-stack](https://github.com/LeeO86/mxl-stack), a collection of open-source MXL media functions with Docker Compose and Kubernetes examples.

![mxl-color-corrector channel page: input/output wipe, colour wheels and master controls](docs/images/web-ui.png)

Version 1.0.0 is the stable settings and API contract. A breaking change needs 2.0.0. [docs/contract-conformance.md](docs/contract-conformance.md) lists how far the corrector meets the media function contract, and the gaps.

## Build

```bash
cd web && npm ci && npm run build && cd ..
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/unit-tests
```

MXL `release/v1.1` at `218ddaa0a08c12ffe75fc475ae65aa3d9eef16d7` is fetched by CMake. `CC_WITH_MXL=OFF` builds the maths, API and unit tests without it.

## Settings

Environment overrides `CC_CONFIG_FILE`, which overrides the defaults. Unknown environment variables are ignored. All settings are read at the start, so a change needs a restart. An invalid value exits **78** and names the setting. Yes/no settings take `true`/`false`, `1`/`0`, `yes`/`no` and `on`/`off` in any case. State the process writes lives only under `CC_STATE_DIR` (default `/config`): `state.json` (corrections and presets) and `routes.json` (receiver connections). Save both to move an instance. There are no secrets.

| Key | Default | Meaning |
| --- | --- | --- |
| `CC_CHANNELS` | `2` | Channels, 1–16 |
| `CC_CLIP` | `legal` | `legal`, `extended`, or `off` |
| `CC_RGB_CLIP` | `off` | RGB gamut clip |
| `CC_READ_OFFSET_GRAINS` | `1` | Whole-grain read offset. Slice mode always follows the writer |
| `CC_PREVIEW_FPS` | `4` | Thumbnail rate, 1–30 |
| `CC_HOLD_MAX_S` | `10` | Seconds a channel holds its last picture while its source is gone or stalled; then black grains flagged invalid (state `no_signal`). `0` holds forever ([Source gone, stalled or re-created](#source-gone-stalled-or-re-created)) |
| `CC_SIMD` | `auto` | CPU code for the colour processing: `auto`, `avx512`, `avx512vl`, `avx2` or `scalar` ([CPU code](#cpu-code-cc_simd)) |
| `CC_LOG_LEVEL` | `info` | `error`, `warn` or `info` |
| `CC_CONFIG_FILE` | unset | JSON object of the keys in this table |
| `CC_STATE_DIR` | `/config` | Writable state directory. `STATE_DIR` is a second name; both set to different paths exit 78, an empty value is not set |
| `MXL_DOMAIN_SCAN_PATH` | `/Volumes/mxl` | Parent of domain directories, mirrors included |
| `MXL_OUTPUT_DOMAIN_DIR` | `/Volumes/mxl/cc-<8 hex>` | This function's domain directory |
| `MXL_OUTPUT_DOMAIN_ID` | UUIDv5 of `NMOS_SEED` | This function's domain id |
| `MXL_HISTORY_DURATION_NS` | `200000000` | Written into a new domain's `options.json` only |
| `MXL_CLEANUP_ON_EXIT` | `false` | On shutdown, delete only this function's output domain; it stays while another process writes a flow in it |
| `NMOS_REGISTRY_ADDRESS` | empty | Static registry. Empty means do not register |
| `NMOS_REGISTRY_PORT` | `3210` | Registration API |
| `NMOS_QUERY_ADDRESS` | registry address | Query API host |
| `NMOS_QUERY_PORT` | registry port + 1 | Query API |
| `NMOS_DNS_SD` | `false` | Must stay false. This build has no DNS-SD browse and no mDNS advertisement |
| `NMOS_PORT` | `3292` | IS-04 and IS-05 HTTP. Nothing listens on `NMOS_PORT+1` |
| `NMOS_SEED` | see below | UUIDv5 seed for node, device, flows, senders, receivers, domain id |
| `NMOS_LABEL` | see below | Node label. Device label is `<label> Color Corrector` when this is set |
| `NMOS_TAGS` | `{}` | JSON object of tag name to array of strings, copied onto the node and device |
| `NMOS_HOST_ADDRESS` | first non-loopback IPv4 | Address announced in the node href and `api.endpoints[].host` |
| `HOST_ID` | hostname | Alias. Used as `NMOS_LABEL` when that is unset. Used as `NMOS_HOST_ADDRESS` only when the value is a non-loopback IP literal |
| `WEB_PORT` | `8140` | Admin UI, REST, `/livez`, `/readyz`, `/metrics`, UI WebSocket, widgets |
| `WIDGET_FRAME_ANCESTORS` | `'self'` | CSP `frame-ancestors` of the `/widget` pages; `/widgets` answers these origins with CORS. `;`, `,` or control characters exit 78 |
| `SHUTDOWN_TIMEOUT_S` | `10` | Budget for SIGTERM. The Deployment grace period must be larger |

`NMOS_SEED` defaults to `<HOST_ID>-cc` when `HOST_ID` is set, otherwise `<hostname>-cc`. `NMOS_LABEL` defaults to `HOST_ID` when that is set, otherwise `MXL Color Corrector`.

`NMOS_HOST_ADDRESS` is the only address announced to other systems. It must be an IP literal. `0.0.0.0`, loopback and hostnames are rejected. The UI does not offer a hostname to copy. Browser access to the UI uses the ingress name; that name is not announced on NMOS.

## Ports and exit codes

| Port | Setting | Role |
| --- | --- | --- |
| 8140 | `WEB_PORT` | UI, API, probes, metrics, `WS /api/v1/events`, widgets; also the IS-04 and IS-05 APIs (for the UI) |
| 3292 | `NMOS_PORT` | IS-04 node API and IS-05 connection API |

Two instances on one host need distinct `WEB_PORT` and `NMOS_PORT`. A port that cannot be bound exits **75**.

| Code | When |
| --- | --- |
| 0 | Clean exit (SIGINT) |
| 75 | Temporary failure, including a port that is in use or an MXL domain that cannot be created |
| 78 | Invalid configuration, including an output `domain_def.json` whose id does not match |
| 143 | SIGTERM |

## API

- `GET /livez`, `GET /readyz`, `GET /metrics`, `GET /statusz`
- `/readyz` answers JSON: `{"status": "ok", "nmos_registered": true, "timing_trusted": true}`. It is 200 once the process serves and, with a registry, the node was registered at least once since the start; before that it is 503 with `status` `starting` or `not registered`. It does not wait for a source. A registry that is lost later changes only `nmos_registered`, not the code.
- `/livez` is 200 while the process answers and its media threads move. It is 503 when a channel's thread has not moved for 10 s; the body and the log (`media_thread_stuck`) name the thread. A missing source, registry or browser never changes it, nor does the start or a stop.
- `GET /api/v1/channels`, `GET/PATCH /api/v1/channels/{n}/controls`
- `POST /api/v1/channels/{n}/bypass`, `/ab`, `/reset`
- Presets: `GET/POST /api/v1/channels/{n}/presets`, `POST …/{name}/recall`, `DELETE …/{name}`, and the same under `/api/v1/presets` for every channel
- `GET /api/v1/channels/{n}/preview/input.jpg` and `output.jpg`
- `GET /api/v1/config/export`, `POST /api/v1/config/import`
- `GET /api/v1/config`: every setting as `{key, value, source}`, `source` being `environment`, `file` or `default`
- `GET /api/v1/settings`, `GET /api/v1/nmos`
- `GET /api/v1/status` (also `/statusz`): `version`, `mxl_revision`, `label`, `simd` ([CPU code](#cpu-code-cc_simd)), the channels and the NMOS summary
- `WS /api/v1/events`
- `GET /widgets`, `GET /widget/controls?channel=<n>`, `GET /widget/bypass?channel=<n>` (with `&theme=dark|light|transparent`), see [Widgets](#widgets)
- IS-04 `/x-nmos/node/v1.3/` and IS-05 `/x-nmos/connection/v1.1/` and `v1.2/` (`single` and `bulk`) on `NMOS_PORT`, and on `WEB_PORT` for the UI's activation form; the device lists the IS-05 controls `urn:x-nmos:control:sr-ctrl/v1.1` and `/v1.2` with href `http://NMOS_HOST_ADDRESS:NMOS_PORT/x-nmos/connection/<version>/`

**Switch an output off with NMOS.** A PATCH with `master_enable: false` on a sender stops writing the channel's output flow, and the flow leaves the domain. The channel goes on reading and correcting (state, controls and preview), the other channels are not touched, and sender, flow and source stay in NMOS. `master_enable: true` writes the same flow id again with the next grain. The state is kept over a restart (`routes.json`) and shown as `sender_enabled` in the status, in the UI ("output off by NMOS") and in the metric `mxl_color_corrector_sender_enabled{sender}` (`sender` is the channel number). The log has `sender_enabled` or `sender_disabled` with the channel, the sender and the client's address.

Each channel has its own thread, so a switch does not disturb the others. A large flow takes time to make and remove. Measured with `MXL_HISTORY_DURATION_NS` at 1 s, 10 times off and on: 1080p50 (0.3 GB) is gone after 14 ms and back after 0.16 s; 2160p50 (1.1 GB) is gone after 0.33 s and back after 0.76 s, and about half of the first 100 pictures are repeated (valid, no gap) while the new memory is used for the first time. While a second instance writes the same flow, the flow stays on the disk.

A PATCH with an unknown or wrong parameter is refused with 400 and changes nothing. Activations can be immediate or scheduled (absolute, relative). A receiver refuses `auto`: it does not know which flow you mean.

Import replaces the channels, presets and IS-05 routes; a document that is refused (400) changes nothing. It is not refused while on air: the picture changes at once. The `settings` object in an export is a snapshot for `production-export`; import does not change ports or identity, which stay on the environment. There is nothing secret to omit.

## Platform

The image is `ghcr.io/leeo86/mxl-color-corrector:1.4.0`, uid 1000, pod network, MXL root hostPath `/Volumes/mxl`, writable `/config`. `deploy/k8s/deployment.yaml` sets `NMOS_HOST_ADDRESS` from `status.podIP`, `MXL_CLEANUP_ON_EXIT=true`, and `terminationGracePeriodSeconds: 20`. `production-down` should SIGTERM and then see the node and this instance's domain disappear.

It works without Linux capabilities (`--cap-drop ALL --security-opt no-new-privileges`) and with a read-only root file system. It writes only the output domain and `CC_STATE_DIR`; it needs no temporary directory and no GPU.

- **Flows:** one `video/v210` flow per channel, `CC_CHANNELS` in all. Size, rate and scan are those of the source; another format of the source gives a new flow id. The flow exists once the channel has a source, and it is made anew under the same id at every switch of the source. The history is `MXL_HISTORY_DURATION_NS` (200 ms).
- **Ports:** receiver `CC <n> Video` feeds sender `CC <n> Video` (group hint `CC <n>:Video`), so tally can be followed upstream. The labels are fixed.
- **Memory:** the output flows count towards the container: 53 MB per 1080p50 channel at 200 ms, about four times that at 2160p50. A full 1080p50 test with one channel used 114 MB in all.
- **CPU:** see [CPU code](#cpu-code-cc_simd); a channel with neutral controls takes 0.16 cores at 1080p50 (Xeon Gold 6136).
- **Time:** the media clock is the host's TAI clock. When its offset is not 37 s, the corrector logs `timing_untrusted`, shows it in `/readyz` and in the metric `mxl_color_corrector_timing_trusted`, and starts anyway.
- **Output domain:** a directory whose `domain_def.json` has another id is not touched (exit 78). At the end the domain is removed only when it still has the own id, holds no other domain, and no other process writes a flow in it (a replacement that started early).

The licences of the software inside the image are in [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md), also in the image under `/usr/share/doc/mxl-color-corrector/`. After a change of a dependency run `scripts/third_party_licenses.py`. Release images have the full version as tag only; there are no moving tags `X.Y` or `X`.

## Source gone, stalled or re-created

A writer that restarts re-creates its flow under the same id, with a new data file. A channel re-opens it by itself, without an IS-05 activation:
- at once on `MXL_ERR_FLOW_INVALID`, or when the head has stood for two grain periods and the flow's file is gone or replaced;
- then after 100, 200 and 500 ms, and every second while it is missing;
- only every 2 s when the same files were opened just before and are invalid again (files copied by another tool);
- every second while nothing is written, when another directory with the same domain id (origin and mirror) has the same flow and its newest grain is less than 500 ms old;
- and at once when its files show up or change, for the whole time it is missing: its domain's `domain_def.json`, the flow directory and its data file, checked every 20 ms (three `stat` calls). The slower retries are left for flows that are there but do not open.

A route to a flow that is not there yet (for example the corrector started before its source) is opened as soon as the flow shows up in a known domain, not after the next backoff step.

A source that is still there but no longer written (a killed writer leaves its flow) counts as stalled after ten grain periods (at least 250 ms) without a write. A writer that pauses for less and catches up loses nothing.

While the source is gone or stalled, the output repeats its last grain at the grain rate, in its own timing, and the state is `holding`. After `CC_HOLD_MAX_S` (default 10 s; 0 holds forever) the picture turns black and the grains are flagged invalid. The state is then `no_signal`, so a multiviewer raises its no-signal alarm and replay stops recording.

Output indices only go up. A source that comes back a little later than the held grains (up to the stall threshold plus 8 grains) is waited for, and the output pauses for the difference. A source further behind (for example a writer indexing by UTC, 37 s behind TAI) gets the output flow made again in its own timing (`mxl_output_recreated`), which readers re-open.

A source that loses data writes invalid grains or leaves grains out. For each of these the output repeats the last valid picture as a valid grain, as in a hold, so readers and mirrors keep a picture. The loss is only visible in the counter below. If the source sends only invalid grains for `CC_HOLD_MAX_S`, the output turns black, flagged invalid, and the state is `no_signal` (log `mxl_source_invalid`). `mxl_color_corrector_invalid_grains_total{channel,cause}` counts them: `flagged` by the writer, or `missing` (never written or never finished). The status has the sum as `invalid_grains`.

Each channel reads on an MXL instance of its own, so a re-open always gets a new reader.

Logs:
- `mxl_source_stalled`;
- `mxl_flow_recreated` (`reason=flow_invalid|flow_replaced|flow_moved`);
- `mxl_reader_error` (`reason=read_error`);
- `mxl_flow_reopen_failed`;
- `mxl_flow_reopened` (`attempts`, `after_ms`);
- `mxl_flow_resume_waiting` (`lag_grains`);
- `mxl_output_recreated` (`lag_grains`);
- `mxl_flow_resumed` (`after_ms`, `held_grains`);
- `mxl_hold_expired`.

The metric is `mxl_color_corrector_flow_reopens_total{channel}`, also `flow_reopens` in the status. Details are in SPECIFICATION §5.3.

## Interlaced input

MXL stores an interlaced flow (`interlaced_tff` or `interlaced_bff`) as fields: each grain is one field, half the frame's lines, at twice the declared `grain_rate`; 1080i50 declares 25/1 and runs 50 grains of 540 lines a second. A channel reads a field and writes a field: its output flow declares the input's `interlace_mode`, rate and frame height, so its grains are the same fields with the same indices, and the field order passes through. The hold, the gap fill and the stall threshold count fields; the hold and the gap fill write each index with the last field of its own parity, so a held frame keeps both fields. Interlaced input runs in whole-grain mode (`fallback_reason` `interlaced`), one field of delay.

Each grain is checked against the flow's declared format (size, slice count) and the flow's grain rate against the declared one. A grain that does not match is skipped, never read or written past its end; the state is then `unsupported`, `mxl_color_corrector_unsupported_grains_total{channel}` (`unsupported_grains` in the status) counts it, and `unsupported_grain` is logged at most every 5 s. A hold that is running goes on meanwhile and turns black after `CC_HOLD_MAX_S`. 1.2.2 and earlier read a 1080i field as 1080 lines and crashed (SIGSEGV).

NMOS: the output flow has the input's `interlace_mode` and `grain_rate` the frame rate (IS-04). The receiver takes progressive at the usual rates, and tff or bff at 25/1 and 30000/1001 (the interlaced rates MXL allows).

## CPU code (`CC_SIMD`)

The image is plain x86-64; the colour processing picks its code at start from what the CPU and the OS offer (cpuid, and XGETBV for the saved register state). Every level writes the same bytes and the same clip statistics as the scalar reference.

| `CC_SIMD` | Code |
| --- | --- |
| `auto` (default) | `avx512` on Ice Lake and later Xeons, AMD Zen 4 and Zen 5; `avx2` on Skylake-SP and Cascade Lake (their 512-bit frequency licence slows the other hyperthread of the core) and on every CPU with AVX2 but no AVX-512 (e.g. i9-9900K, EPYC Rome/Milan); `scalar` without AVX2 |
| `avx512` | AVX-512 on 512-bit registers (16 v210 groups per step) |
| `avx512vl` | AVX-512 instructions on 256-bit registers (masks, 32 registers) |
| `avx2` | AVX2 |
| `scalar` | the reference code |

A level the CPU does not have falls back to the best one below it, with a warning in the log; any other value exits 78. The choice is in the start log (`simd avx2 (CC_SIMD=auto, cpu avx512 (skylake-sp))`), in the status (`"simd": {"level", "requested", "auto", "cpu", "cpu_family"}`) and in the metric `mxl_color_corrector_simd_level{level="avx2"} 1`.

On the lab's Xeon Gold 6136 (Skylake-SP), 2 channels of 1080p50 test-player bars (gain 110 %, saturation 120 %, pedestal 1 %), all grains on time, CPU per channel:

| RGB gamut clip | 1.1.1 | `avx2` | `avx512vl` | `avx512` |
| --- | --- | --- | --- | --- |
| off | 0.199 | 0.166 | 0.155 | 0.135 |
| on | 0.841 | 0.725 | 0.583 | 0.435 |

`avx512` saves 19 % (off) and 40 % (on) there, but it costs a workload on the same core's other hyperthread 3.4–4 % against `avx2` (the rule for `auto` allows less than 3 %). Set it on Skylake-SP hosts whose cores are not shared; `avx512vl` saves 20 % with RGB gamut clip on bars-like pictures (about 8 % on camera pictures) and costs the neighbour nothing. Details and the per-CPU numbers: [docs/performance.md](docs/performance.md).

## Controls

`PATCH /api/v1/channels/{n}/controls` accepts any subset; a value out of range answers 400 and changes nothing. Percentages are of the nominal range (Y 64–940), gain and saturation of unity.

| Control | Field | Range | Default |
| --- | --- | --- | --- |
| White colour (R, G, B gain trims) | `white: {r, g, b}` | −100 … +100 % (was ±20 % before 1.1.0) | 0 |
| Black colour (R, G, B pedestal trims) | `black: {r, g, b}` | −100 … +100 % (was ±5 %) | 0 |
| Gain | `gain` | 0 … 200 % | 100 |
| Pedestal | `pedestal` | −100 … +100 % (was ±10 %) | 0 |
| Brightness | `brightness` | −100 … +100 % (was ±20 %) | 0 |
| Saturation | `saturation` | 0 … 200 % | 100 |
| Colour wheels | `white_wheel`, `black_wheel: {x, y}` | −1 … +1 | 0 |

The R, G, B trims are the parameters. A colour wheel is a view of their tint: `+x` is red (Cr), `+y` is blue (Cb), and its rim is a luma-neutral tint of 20 % (white) or 5 % (black), as in 1.0. Sending a wheel position sets the trims' tint and keeps their luma part (what R, G and B share), so a wheel never changes brightness; the wheel position in every answer is read back from the trims. A tint beyond the wheel's reach (set with the trims) is shown on the rim in its direction. When a patch has both `white` and `white_wheel`, the trims win. A trim object may name one channel only, e.g. `{"white": {"g": 4}}`.

Clipping keeps the output legal at any setting (`clip`: `legal` Y 64–940 and C 64–960, `extended` 4–1019, `off` 0–1023). Every corner of the ranges fits the 32-bit fixed-point path; the unit tests check each one against the double-precision reference.

## Web UI

Tabs with their own address: **Overview** (every channel with its output picture, state, source, processing mode, A/B and clipping), **Channel** (input and output pictures with a wipe; bypass, A/B and reset; white and black colour as a wheel or as RGB pots; gain, pedestal, brightness and saturation faders; clip and RGB gamut clip; presets of the channel and of every channel with save, recall and delete), **NMOS** (node, registration, receivers and senders, IS-05 activation and disable), **Status** (probes, versions, per channel counters from `/metrics`) and **Settings** (every setting with its origin; export and import). Light and dark follow the browser.

Each colour section has a *Wheel* / *RGB* switch, kept in the browser. An RGB pot is a slider with − and + buttons for 0.1 % steps (held, they repeat), an exact value field and a reset; it works with a mouse, a keyboard and a touch screen. The wheel and the pots move the same trims, so each shows what the other set. Reset asks for a second press. Open UIs and widgets stay in sync on the WebSocket; the page sends at most 30 changes per second.

## Widgets

Operator screens (the platform's production designer) frame single controls of the corrector:

| Widget | Query | Minimum size | Shows |
| --- | --- | --- | --- |
| `controls` | `channel` (required) | 480×360 | white and black colour (wheel or RGB pots), gain, pedestal, brightness and saturation |
| `bypass` | `channel` (required) | 260×110 | bypass on and off, the A/B slot, reset (press twice) |

`GET /widgets` lists them with a JSON schema of their parameters; it answers an `Origin` that `WIDGET_FRAME_ANCESTORS` names (or `*`) with `Access-Control-Allow-Origin` and `Vary: Origin`, and answers GET only. `GET /widget/<id>?channel=<n>[&theme=dark|light|transparent]` is the page without the app around it, on the corrector's own API; a bad parameter answers 400, an unknown widget 404. Only these routes carry `Content-Security-Policy: frame-ancestors <WIDGET_FRAME_ANCESTORS>` (default `'self'`), and none carries `X-Frame-Options`. The page posts `{type: "widget-ready"}` and `{type: "widget-size", w, h}` to its parent.

The pictures are low-rate JPEG thumbnails (`CC_PREVIEW_FPS`), not video: the corrector has no WebRTC or HLS preview, so the platform's preview settings (`PREVIEW_*`) do not apply.
