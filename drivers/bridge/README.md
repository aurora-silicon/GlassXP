# NT 5 bridge

This demand-start x86 kernel driver mediates the firmware interfaces used by both guests. It never grants port access, a physical mapping or a host pointer to a process. Run the desktop lab as a local administrator in an isolated, disposable guest. Keep firmware control of clocks, thermal limits and fan speeds.

## Failure modes to exercise before deploying

- A normal PC, another board, a stale build, wrong NT release, missing ROM banner, truncated identity or checksum mismatch must reject driver startup before service I/O. An unavailable feature must not block the others.
- Invalid IOCTL access, secondary names, callers without administrative membership, undersized buffers, foreign owners and handles after cleanup must not reach a port. Oversized payloads must not be parsed. Credentials must not be written to diagnostics or left in request buffers.
- SMC data may be absent, changing, stale or malformed. Require an even, nonzero and unchanged sequence around the copy. Reject unknown flags or reserved bytes. The trackpad counter can wrap and change while being read. Accept only stable samples and never consume unvalidated data.
- Simultaneous Wi-Fi and graphics clients need independent ownership. Losing one handle must not close another service. Process termination during a transfer must run cleanup. Never expose all ports, bypass firmware admission or enable a software renderer after a hardware error.
- A failed service start must leave no device link or mapped memory. A repeated load and unload must not reuse stale state. Keep an existing file or service intact if installation encounters a name collision.
- Run the same package against original guest exports and offline disposable installations. Collect OS, build, file digests, status codes, capability bits and workload evidence without identifiers. A negative test on a generic PC only establishes refusal. A hardware pass needs live J516c firmware and observations from each guest.

## ABI

Read the Aurora CSM ROM banner at 0xFE000 and the GXP1 record at 0xFD080. The record consists of eight little-endian 32-bit words. They contain the signature, version 1, byte count 32, live chip ID, live board ID, offered interfaces, a zero reserved word and the additive checksum. These are compatibility checks, not authentication. The firmware retains independent live hardware and resource checks. A build that only publishes a generic virtual PC cannot open the bridge.

See [the shared header](../../include/gxp.h) for control codes. The device accepts only buffered requests. Each request runs synchronously at PASSIVE_LEVEL. A failed discovery is final for that driver load. The telemetry IOCTLs (`GXP_IOCTL_SMC`, `GXP_IOCTL_TRACKPAD`, `GXP_IOCTL_PANEL_STATUS`) have no input and return fixed records on a read-only handle. Wi-Fi control, graphics, and panel brightness stepping (`GXP_IOCTL_PANEL_STEP`) require a read/write file, with at most one independent owner per service. Open with read and write sharing so other clients can use independent services. Panel status and step requests additionally require J516c identity (`0x6031` / `0x46`) and live `DXP1` firmware port validation (`0x50D0..0x50DC`), with no new BIOS capability bit required.

A GPU probe may run while a renderer holds the bridge. Only a successful
GPU open takes ownership. Close and file cleanup release it. Probes and
failed opens leave ownership unchanged. The bridge serializes validation
and execution under one mutex and saves the operation code before the
buffered reply overwrites the request.
