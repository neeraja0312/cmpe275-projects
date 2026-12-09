# Contract change log

Files covered: `work/include/shmem.h`, `work/include/pgasnet/pgx.h`,
`work/src/transport.h`.

**Status: frozen v2.** The headers changed after the first handoff (the
2026-12-01 entries below) and were then used by the completed TCP transport,
WSL2 verification, and three-laptop session. Future contract changes require
agreement from all three teammates and one line here.

| Date | File | Change | Why | Agreed by |
|---|---|---|---|---|
| 2026-12-01 | all three headers | Initial draft v1 (N1). `transport.h` adds `width` to `Atomic`, `HeapSlice` to `OpHandler`, and the `ConfigFromEnv`/`MakeTransport` hooks. `shmem.h` adds the legacy atomic names `fadd`, `finc`, `cswap`, `swap`. | First version, not yet frozen. | Neeraja (drafted) |
| 2026-12-01 | `src/transport.h` | `Transport::Start()` added; `Shutdown()` may repeat; `Atomic`'s `old` never null; deadlines for put/get/atomic/call/quiet belong to the transport; all requests per source-target pair are ordered; truncated RPC output must not exceed `out_cap`; stub moves to `stub/` and is dropped from the build when `src/transport_*.cpp` exists; `ConfigFromEnv` must return a single PE without `PGASNET_PEERS`. | Audit findings F1, F2, F4, F7, F8. | Neeraja (drafted) |
| 2026-12-01 | `include/pgasnet/pgx.h` | Added `pgx_seq_write/read/read_cached`, `PGX_SEQ_HEADER`, `pgx_seq_cache`; `pgx_strerror` takes `int`; `pgx_*` functions that return a code never abort. | D12 coherent reads; audit F5 and UBSan finding. | Neeraja (drafted) |
| 2026-12-01 | `include/shmem.h` | `wait_until` takes `volatile T*`; malloc/barrier/timeout comments corrected; init-after-finalize documented. | Audit findings F14, F5, docs. | Neeraja (drafted) |
| 2026-12-01 | `include/pgasnet/loopback.h` | `LoopbackOptions::delay_nbi_puts`; `Kill` ignores out-of-range PEs. | Audit F9, e2e finding 4. | Neeraja (drafted) |
