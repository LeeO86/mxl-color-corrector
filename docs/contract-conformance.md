# Conformance with the media function contract

State: version 1.3.0 and the unreleased changes, contract version 1.0 (27 December 2026). "Lab" means checked by hand with this code on one x86-64 host without a real replication agent. Requirements for the platform (PLT) are not listed.

Gaps: WID-8, REL-8, REL-9 (and so CON-1).

## 1. Conformance

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| CON-1 | gap | All MUST rules that apply are met except the ones marked "gap" below and the exception in HLT-2 |
| CON-2 | met | This table |
| CON-3 | met | This table: the reason is in the row |
| CON-4 | met | This file |

## 2. Configuration

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| CFG-1 | met | `src/config.cpp`, `CC_CONFIG_FILE` |
| CFG-2 | met | `lookup()` in `src/config.cpp`; `tests/unit/test_config.cpp` |
| CFG-3 | met | Only the known names are read from the environment |
| CFG-4 | met | Exit 78 with the name of the setting; `tests/integration/startup.py`, `tests/unit/test_config.cpp` |
| CFG-5 | met | README "Settings" |
| CFG-6 | met | All names of Annex A that apply; `STATE_DIR` is a second name of `CC_STATE_DIR` |
| CFG-7 | not applicable | The function has no secrets |
| CFG-8 | met | No outgoing connections except the NMOS registry; proxy variables are not read |
| CFG-9 | met | State holds no identity, address or port; the import does not change settings |

## 3. MXL

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| MXL-1 | met | `findDomain()` in `src/mxl_source.cpp`, looked up at every open: of several directories with one id, the one with the live flow; `tests/mxl/test_flow_reopen.cpp`, lab. Live means that the newest grain is less than 500 ms behind TAI, so a source that indexes further behind is not preferred over a dead copy |
| MXL-2 | met | `openOwn()` in `src/engine.cpp` |
| MXL-3 | met | `openOwn()`: error log, exit 78, no change and no flow clean-up in that directory; `tests/integration/startup.py` |
| MXL-4 | met | Only `MXL_OUTPUT_DOMAIN_DIR` is written, and only with the own id |
| MXL-5 | met | `openOwn()` writes `domain_def.json` and `options.json` only when they are missing |
| MXL-6 | met | No `hostIPC` in `deploy/k8s/deployment.yaml` |
| MXL-7 | met | `video/v210` in and out |
| MXL-8 | met | The flow id comes from seed, channel and format; README "Platform" |
| MXL-9 | met | `MXL_HISTORY_DURATION_NS`, default 200 ms |
| MXL-10 | met | README "Platform" |
| MXL-11 | not applicable | No audio flows |
| MXL-12 | met | `tests/integration/reopen.py`, `tests/mxl/test_flow_reopen.cpp`; lab: source paused, stopped, killed, replaced (also by another rate or raster, and after an invalid last grain), domain gone, files renamed, two directories with one domain id. Flow files copied by another tool are invalid for MXL at every read: they are opened again about every 2 s and the hold goes on (`reopen.py`); a new flow is read at once. Not tested with a real replication agent |
| MXL-13 | met | `invalid_grains_total`, `late_grains_total`; the output repeats the last valid picture as a valid grain for up to `CC_HOLD_MAX_S`; `tests/integration/invalid_source.py` |
| MXL-14 | met | `CC_READ_OFFSET_GRAINS` in whole-grain mode; slice mode follows the writer and needs none |
| MXL-15 | met | `CMakeLists.txt` and `docker/Dockerfile` name a commit |
| MXL-16 | met | Label `io.dmf.mxl.revision`; the common commit is up to the platform |
| MXL-17 | met | The commit has not changed since 1.0.0 |
| MXL-18 | met | `mxlGarbageCollectFlows` runs only on the own output domain, after its id was checked |

## 4. Time

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| TIM-1 | met | Output indices are the input's; a hold uses `mxlGetCurrentIndex` |
| TIM-2 | met | The input paces the output, TAI paces a hold |
| TIM-3 | met | `src/util/taiclock.hpp`; log `timing_untrusted`, `/readyz` `timing_trusted`, metric `timing_trusted`. The offset 37 s is fixed in the code. The wrong-offset case is not tested |
| TIM-4 | not applicable | The channels are independent |
| TIM-5 | met | README, metric `added_latency_seconds` |

## 5. NMOS

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| NMOS-1 | met | `src/nmos.cpp`, an own implementation. AMWA IS-04-01, IS-05-01 and IS-05-02 (IS-05 v1.2, two channels, nmos-cpp registry): no failure. With IS-05 v1.1 the tests fail only where the v1.1 schemas do not know the MXL transport. The suites are run by hand, not in CI |
| NMOS-2 | met | Transport `urn:x-nmos:transport:mxl`, `mxl_domain_id`, `mxl_flow_id`, IS-05 v1.2 (v1.1 is still there). AMWA BCP-007-03-01: no failure |
| NMOS-3 | met | UUIDv5 of the seed; `lifecycle.py`: same ids after a restart |
| NMOS-4 | met | The key is the channel number, which is the name of the port |
| NMOS-5 | met | The seed is part of every UUIDv5 name |
| NMOS-6 | met | `src/nmos.cpp` |
| NMOS-7 | met | `NMOS_TAGS` on node and device |
| NMOS-8 | met | Sender `CC <n>:Video`, receiver `CC <n>:Video In` |
| NMOS-9 | met | README "Platform" |
| NMOS-10 | met | The channel number is in the label |
| NMOS-11 | not applicable | Users cannot change labels |
| NMOS-12 | met | `CC_CHANNELS`; the format follows the source |
| NMOS-13 | met | README "Settings" |
| NMOS-14 | met | There is no DNS-SD and no mDNS in this build |
| NMOS-15 | met | `lifecycle.py`: registry lost, back empty, registered again without a restart |
| NMOS-16 | met | `selectHostAddress()` in `src/config.cpp` |
| NMOS-17 | met | Loopback, 0.0.0.0 and host names end with exit 78 |
| NMOS-18 | not applicable | No public browser URLs are announced |
| NMOS-19 | met | Lab: after a change of rate and raster IS-04, IS-05, status and the files agree |
| NMOS-20 | met | `sr-ctrl` controls v1.1 and v1.2, and PATCH on `/staged`; `lifecycle.py` |
| NMOS-21 | met | Lab: `false`, then `true` without other parameters opens the flow again (0.05 s) |
| NMOS-22 | met | One state for both APIs; the registry is updated at once (`lifecycle.py`: within 1 s) |
| NMOS-23 | met | State `waiting`; the flow is opened when it appears |
| NMOS-24 | met | `routes.json`; lab: SIGKILL and start, the channel runs again |
| NMOS-25 | met | It sends nothing to other nodes |
| NMOS-26 | met | A refused PATCH gives 400 (423 while an activation is scheduled) and changes nothing. A sender's `master_enable: false` takes its flow off the disk; `sender_enable.py` compares `/staged`, `/active`, IS-04 and the disk |
| NMOS-27 | met | The APIs answer before the channels start |

## 6. Network

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| NET-1 | met | `WEB_PORT`, `NMOS_PORT`; no other listeners |
| NET-2 | met | Both ports are settings; not tested with two instances at once |
| NET-3 | met | Lab: port in use → exit 75 |
| NET-4 | met | `deploy/k8s/deployment.yaml` uses the pod network |
| NET-5 | not applicable | No other listeners |
| NET-6 | not applicable | No listeners inside the container only |
| NET-7 | met | The page uses its own origin only, `wss:` under HTTPS. It needs its own host name (paths start with `/`). Not tested behind a proxy |
| NET-8 | not applicable | No uploads |

## 7. Health

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| HLT-1 | met | 200 without any external system; 503 when a media thread has not moved for 10 s; `tests/integration/startup.py` |
| HLT-2 | met, with one exception | API and registration: `lifecycle.py`. **Exception:** a channel has no output flow on disk before its first source, because the output has the format of the source. `/readyz` is 200 then. Accepted for this function |
| HLT-3 | met | Sources are not part of it |
| HLT-4 | met | One thread per connection; `lifecycle.py` with a client that does not read; lab: 1200 idle connections on the web port and on the NMOS port (limit 1024 open files), both ports and the probes answer. Not tested on a fully loaded host |
| HLT-5 | met | 503 `starting` until the channels run |
| HLT-6 | met | README "Ports and exit codes"; lab: 75, 78, 143 |

## 8. Shutdown

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| SHD-1 | met | End of `src/main.cpp`; `lifecycle.py` |
| SHD-2 | met | `removableDomain()`: own id, no other domain inside; `hasActiveWriter()`: no other process writes in it; `tests/mxl/test_flow_reopen.cpp`, `tests/integration/overlap.py` |
| SHD-3 | not applicable | No child processes or long jobs |
| SHD-4 | met | Lab: 4.6 s with a registry that does not answer (limit 10 s) |
| SHD-5 | met | Lab: SIGKILL and start, same ids, the channel runs |
| SHD-6 | met | The example has one replica; stop the old instance before its replacement starts |

## 9. State

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| STA-1 | met | `CC_STATE_DIR` |
| STA-2 | not applicable | No library and no runtime data |
| STA-3 | met | README "Settings": `state.json`, `routes.json` |
| STA-4 | met | Read before the channels start |
| STA-5 | met | `src/util/atomic_file.hpp` |
| STA-6 | met | Corrections, presets and ids only |
| STA-7 | met | The state of 1.x is read; wheel positions of 1.0 are converted. A newer format does not exist yet |
| STA-8 | not applicable | No library |
| STA-9 | not applicable | No library |
| STA-10 | not applicable | No uploads |
| STA-11 | met | `tests/unit/test_api.cpp`: a full volume leaves the old file complete. The change is active but not saved; only the log says so |
| STA-12 | not applicable | No playback; the saved connections come back (NMOS-24) |
| STA-13 | not applicable | No secrets |

## 10. Export and import

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| EXP-1 | met | Channels, presets, connections, and the settings for information |
| EXP-2 | met | `tests/unit/test_api.cpp`: a refused document changes nothing |
| EXP-3 | met | README "API" |
| EXP-4 | not applicable | No secrets |
| EXP-5 | not applicable | No media files |

## 11. API and user interface

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| API-1 | met | README "API". No OpenAPI document (only recommended) |
| API-2 | met | WebSocket `/api/v1/events`; a client that does not read is dropped after 1 s and does not hold up media (`tests/unit/test_api.cpp`) |
| API-3 | met | The page shows the state of the server |
| API-4 | not applicable | No API token is supported |
| API-5 | met | `/api/v1/status`, metric `build_info` |

## 12. Observability

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| OBS-1 | met | `/metrics` |
| OBS-2 | met | `mxl_color_corrector_` |
| OBS-3 | met | No metric was renamed or removed since 1.0.0 |
| OBS-4 | met | Labels are channel numbers and fixed words |
| OBS-5 | met | `build_info{version,mxl_revision}` |
| OBS-6 | met | `timing_trusted` |
| OBS-7 | not applicable | No real-time scheduling |
| OBS-8 | met | `late_grains_total`, `invalid_grains_total{cause}`, `unsupported_grains_total`, `flow_reopens_total`, per channel |
| OBS-9 | met | Counters are atomics; the effect was not measured on its own |
| OBS-10 | met | JSON to stderr with a level; repeating errors are limited |
| OBS-11 | met | `tests/unit/test_api.cpp`: one `# TYPE` line per name |

## 13. Previews

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| PRV-1 to PRV-8 | not applicable | No video preview, only JPEG pictures at a low rate in the function's own page |

## 14. Widgets

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| WID-1 | met | Lab: `/widgets` is valid JSON with the required fields |
| WID-2 | met | `WidgetPage.vue` |
| WID-3 | met | `src/api.cpp`; an invalid value ends with exit 78 |
| WID-4 | met | `src/api.cpp` |
| WID-5 | met | Lab: 400, 404, 405 |
| WID-6 | met | `WidgetPage.vue` |
| WID-7 | met | Measured in Chromium at `min_size`: no scroll bars |
| WID-8 | gap | No action needs hover or a right click, but buttons are 17 to 36 px high at `min_size` (44 px is recommended) |
| WID-9 | met | `WidgetPage.vue`: without the server the content is dimmed, locked and marked "Connection lost"; it reconnects by itself |
| WID-10 | met | Reset needs a second press |
| WID-11 | met | There is no login |
| WID-12 | met | Ids and parameters have not changed since 1.1.0 |

## 15. Tally

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| TAL-1 to TAL-6 | not applicable | The function takes no part in tally |
| TAL-7 | met | README "Platform" |

## 16. Resources, real time, security

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| SEC-1 | met | uid 1000 in the image; lab: also with uid and gid 12345 |
| SEC-2 | met | Lab: `--cap-drop ALL --security-opt no-new-privileges` |
| SEC-3 | met | Lab: `--read-only`; no temporary directory needed (README) |
| SEC-4 | not applicable | It writes its own domain |
| SEC-5 | not applicable | No files or archives |
| RES-1 | met | README "Platform", `docs/performance.md` (with the CPU type) |
| RES-2 | not applicable | It does not bind threads to CPUs |
| RES-3 | not applicable | No memory checks |
| RES-4 | met | AVX2 and AVX-512 are chosen at run time (`CC_SIMD`); CI runs older CPUs with an emulator |
| RES-5 | met | Nothing in the function prevents exclusive CPUs; not tested |
| RES-6 | met | README "Platform" |
| RT-1 | met | No real-time scheduling, so it is always off |
| RT-2 to RT-5 | not applicable | No real-time scheduling |
| GPU-1 | met | README "Platform": no GPU |
| GPU-2, GPU-3 | not applicable | No GPU |
| CLS-1 to CLS-6 | not applicable | A production function, not a gateway or replication agent |

## 17. Image, repository, release

| Requirement | Status | Evidence or reason |
| --- | --- | --- |
| REL-1 | met | `.github/workflows/publish.yml` never pushes a release tag twice, and no moving tags |
| REL-2 | met | Versions since 1.0.0 |
| REL-3 | met | `docker/Dockerfile` and `publish.yml` |
| REL-4 | met | `publish.yml` builds the image of a tag only after all unit and integration tests of its commit passed |
| REL-5 | met | `lifecycle.py`: start, ready, SIGTERM, node gone, domain removed, same ids after a restart |
| REL-6 | met | README, CHANGELOG, LICENSE, examples, `THIRD_PARTY_LICENSES.md` (checked in the CI, and in the image) |
| REL-7 | met | Tracked files searched on 27 December 2026 |
| REL-8 | gap | The release notes have the changes and the digest, but not the MXL commit, what the platform has to change, or the rollback |
| REL-9 | gap | No fixed step for this yet |
