# LocalSend receiver verification
- Receiver only, v2.2 REST over TLS, protocol reference:
  https://github.com/localsend/protocol
- SD-card folder picker and persistent destination, accept/decline, optional PIN.
- LocalSend helper Go 1.24.12, no external modules, static MIPS little-endian
  soft-float build; no new dynamic library dependencies.
- Tests: path checks, actual TLS client certificate, PIN, rejection, token,
  upload, duplicate no-overwrite, SHA mismatch and partial cleanup; packaged
  process smoke test runs actual HTTPS with file-based UI IPC and graceful stop.
- Existing Sonix simulator and Car Mode regression tests, plus control-centre
  migration/normal/glass event tests. CI builds the MIPS player and checks ABI,
  emulates the helper and verifies the SD-card ZIP and SHA-256.
- Local native host build, both UI smoke tests, Go race tests, and actual
  TLS transfers on x86 and emulated MIPS (24Kf) passed. Local multicast on
  the physical Wi-Fi interface is unverified.
- Physical hardware remains unverified. Start with a small non-music test
  file on a backed-up SD card. Check actual free memory, discovery, real
  Android/Linux LocalSend, PIN, cancellation, paths and library scan before
  accepting large batches. Close receiver before playing music. If unstable,
  restore the prior SD-card backup; do not flash firmware.
