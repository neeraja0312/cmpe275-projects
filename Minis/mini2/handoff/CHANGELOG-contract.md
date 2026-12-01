# Contract change log

Files covered: `work/include/shmem.h`, `work/include/pgasnet/pgx.h`,
`work/src/transport.h`.

Frozen at Tue Dec 1, noon, after all three of us have read them. After that,
every change needs agreement from all three and one line here.

| Date | File | Change | Why | Agreed by |
|---|---|---|---|---|
| 2026-12-01 | all three headers | Initial draft v1 (N1). `transport.h` adds `width` to `Atomic`, `HeapSlice` to `OpHandler`, and the `ConfigFromEnv`/`MakeTransport` hooks. `shmem.h` adds the legacy atomic names `fadd`, `finc`, `cswap`, `swap`. | First version, not yet frozen. | Neeraja (drafted) |
