# Rules taken from the OpenSHMEM specification, how pgasnet enforces them, and what checks them

**Source.** OpenSHMEM Application Programming Interface, Version 1.5, tagged
`v1.5` in the official specification repository and PDF
(`https://github.com/openshmem-org/specification/tree/v1.5`, PDF:
`https://www.openshmem.org/site/sites/default/site_files/OpenSHMEM-1.5.pdf`).
The exact section/page map is below. `OMPI` is the Open MPI `shmem_malloc(3)`
man page and is used only as a supplementary implementation reference.

Quoted text is verbatim. **Match:** *same*, *stronger* (we promise more), *differs*, or *ours* (the
specification leaves it undefined and we define it).

| ID | Rule in the source | Source | pgasnet | Checked by | Match |
|---|---|---|---|---|---|
| R-init | "all PEs must call [it] before any other OpenSHMEM routine" | `shmem_init.tex` | calls before init report `PGX_ERR_NOT_INIT` (`With`, `src/report.h`) | `ops_use_before_init_and_double_init`, `rpc_not_available_before_init` | ours |
| R-init2 | a second `shmem_init` "results in undefined behavior" | `shmem_init.tex` | a second init reports `PGX_ERR_ARG`; init after finalize is allowed (`shmem_init`, `src/api.cpp`) | `init_single_pe_from_environment` | ours |
| R-fin | finalize is collective and the last library call | `shmem_finalize.tex` | `Runtime::Finalize`: barrier, then transport shutdown | `init_single_pe_from_environment` | same |
| R-alloc | `shmem_malloc`/`free` are collective; differing arguments are undefined | `shmem_malloc.tex`, OMPI | deterministic first-fit gives equal offsets (`Runtime::Malloc`); differing sizes are **not detected** | `heap_blocks_are_symmetric_across_pes` | same |
| R-alloc-sync | `shmem_malloc` has a barrier on exit | `shmem_malloc.tex`, OMPI | `Runtime::Malloc` ends in a barrier, also on failure | `heap_blocks_are_symmetric_across_pes` | same |
| R-free-sync | "`shmem_free` calls a barrier on **entry**" | `shmem_malloc.tex` | `Runtime::Free` releases the block first and calls the barrier **afterwards** | `heap_free_reuses_and_coalesces` | **differs** |
| R-zero | "When size is zero, [`shmem_malloc`] performs no action and returns a null pointer" | `shmem_malloc.tex` | returns a minimum-size block and still synchronizes | `heap_zero_size_and_accessibility` | **differs** |
| R-pe | the PE argument names a remote PE | `shmem_put.tex` | out of range reports `PGX_ERR_PE` (`Runtime::Put/Get/Atomic/Call`) | `ops_argument_errors` | ours |
| R-sym | remote addresses are symmetric data objects | `shmem_put.tex`, `memory_model.tex` | **only the symmetric heap** is remotely accessible, not static data; anything else reports `PGX_ERR_BOUNDS` | `ops_argument_errors` | **differs** |
| R-rma | a blocking put returns once the data "has been copied out of the source array" | `shmem_put.tex` | returns only after the **target has applied** it | `ops_put_get_every_pair_and_size`, `veracity_large_transfers` | stronger |
| R-order | successive puts "may deliver data out of order unless a call to `shmem_fence` is introduced" | `shmem_put.tex` | all requests from one PE to one PE are applied in issue order (`src/transport.h`) | `litmus_puts_to_one_target_apply_in_issue_order`, `litmus_message_passing_with_atomic_flag` | stronger |
| R-fence | "only provides per-PE ordering guarantees and does not guarantee completion" | `shmem_fence.tex` | `shmem_fence` does nothing, because of R-order | `sync_fence_orders_data_before_flag`, `litmus_fence_does_not_order_across_targets` | same |
| R-quiet | quiet "ensures completion of all operations ... issued by the calling PE" | `shmem_quiet.tex`, `shmem_put_nbi.tex` | `Transport::Quiet` waits for every outstanding put | `sync_nbi_put_is_invisible_until_quiet`, `litmus_quiet_orders_across_targets`, `litmus_quiet_completes_puts_to_all_targets` | same |
| R-barrier | `barrier_all` completes previously issued remote updates before synchronizing | `shmem_barrier_all.tex` | `Runtime::Barrier(true)`: quiet, then dissemination barrier | `sync_barrier_makes_prior_puts_visible`, `veracity_all_to_all_checksums` | same |
| R-sync | `sync_all` "does not ensure completion of remote memory updates" | `shmem_sync_all.tex` | `Runtime::Barrier(false)` | `sync_barrier_all_completes_nbi_puts_but_sync_all_does_not` | same |
| R-atomic | atomic routines on the same location and datatype are exclusive | `memory_model.tex` | hardware atomics at the target (`DoAtomic`, `src/runtime.cpp`) | `ops_atomic_counter_under_contention`, `veracity_counters_lose_no_updates` | same |
| R-mixed | atomic and non-atomic concurrent access to one location is undefined | `memory_model.tex` | not detected; consistent snapshots need `pgx_seq_*` | `seq_readers_never_see_torn_snapshots` | same |
| R-nonfetch | a non-fetching atomic "may return before the operation executes" | `atomics_intro.tex` | `atomic_set` waits for the target's reply | `ops_int_atomics_and_legacy_names` | stronger |
| R-align | typed addresses must be naturally aligned | `memory_model.tex` | checked for atomics and `wait_until` (`PGX_ERR_ALIGN`), **not** for typed put/get | `ops_argument_errors` | same (undefined if violated) |
| R-wait | `wait_until` must not return before the update of the watched value "is fully complete" | `shmem_wait_until.tex` | acquire load of the 4- or 8-byte value (`Runtime::WaitUntil`); adds a deadline | `sync_wait_until_all_comparisons`, `sync_wait_until_is_woken_by_a_remote_put`, `veracity_token_ring` | stronger |
| R-access | `pe_accessible`/`addr_accessible` return 1 or 0 | `shmem_pe_accessible.tex`, `shmem_addr_accessible.tex` | also returns 0 for a peer known to be dead | `heap_zero_size_and_accessibility`, `sync_dead_peer_fails_operations_and_barrier` | same |
| R-fail | (the specification defines no error returns for a lost peer) | — | operations and `quiet` report `PGX_ERR_UNREACHABLE` in return mode; abort by default | `litmus_quiet_reports_a_put_to_a_dead_peer`, `tcp_dead_peer_*` | ours |

## Differences to state in the report

1. **`shmem_malloc(0)`** returns a block; the specification says it returns null and does nothing.
2. **`shmem_free`** synchronizes after releasing, not before. A later `shmem_malloc` is collective, so the block cannot be handed out again before every PE has passed the barrier, but the order is not the specified one.
3. **Only the heap** is remotely accessible.

## Verified OpenSHMEM 1.5 citation map

Page numbers are the printed PDF pages in the tagged Version 1.5 document.

| Rules | Exact section and page |
|---|---|
| R-init, R-init2 | §9.1.1, **p. 16**, `SHMEM_INIT` |
| R-fin | §9.1.4, **p. 18**, `SHMEM_FINALIZE` |
| R-alloc, R-alloc-sync, R-free-sync, R-zero | §9.3.1, **p. 27**, `SHMEM_MALLOC, SHMEM_FREE, SHMEM_REALLOC, SHMEM_ALIGN` |
| R-pe, R-rma, R-order | §9.6, **p. 50**, and §9.6.1.1, **p. 50**, RMA and `SHMEM_PUT` |
| R-sym | §3, **pp. 3–4**, Memory Model; §3.1, **p. 4**, Pointers to Symmetric Objects |
| R-fence | §9.11.1, **p. 132**, `SHMEM_FENCE` |
| R-quiet | §9.11.2, **p. 134**, `SHMEM_QUIET` |
| R-barrier | §9.9.1, **p. 89**, `SHMEM_BARRIER_ALL` |
| R-sync | §9.9.4, **p. 94**, `SHMEM_SYNC_ALL` |
| R-atomic, R-mixed | §3.2, **p. 4**, Atomicity Guarantees; §9.7, **p. 60**, Atomic Memory Operations |
| R-nonfetch | §9.7, **p. 60**, Atomic Memory Operations |
| R-align | §3.1, **p. 4**, Pointers to Symmetric Objects |
| R-wait | §9.10.1, **p. 111**, `SHMEM_WAIT_UNTIL` |
| R-access | §9.1.6, **p. 20**, `SHMEM_PE_ACCESSIBLE`; §9.1.7, **p. 21**, `SHMEM_ADDR_ACCESSIBLE` |
| R-fail | No corresponding required error rule in OpenSHMEM 1.5; this is a pgasnet extension and is intentionally marked “ours.” |

The table's source-file names are retained because they map directly to the
tagged LaTeX source; the section/page map is the citation form to use in the
report.
