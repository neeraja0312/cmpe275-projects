# Mini 2 citation register

Every source listed here was selected for a specific statement in the report.
The OpenSHMEM section and page numbers are the printed pages in Version 1.5.

| ID | Full citation | Link | Section/page used | Supports |
|---|---|---|---|---|
| [1] | CMPE 275, *Multi-process shared memory coherency (v0.1)*, assignment handout | `mini2-dist-memory.md` in this repository | Goals, restrictions, deliverables | Project question, peer-based design, dependency and testing requirements |
| [2] | OpenSHMEM Specification, Version 1.5, OpenSHMEM Consortium | [openshmem-org/specification v1.5](https://github.com/openshmem-org/specification/tree/v1.5) and [PDF](https://www.openshmem.org/site/sites/default/site_files/OpenSHMEM-1.5.pdf) | §3 pp. 3-4; §3.1 p. 4; §3.2 p. 4; §9.1.1 p. 16; §9.1.4 p. 18; §9.3.1 p. 27; §9.6.1.1 p. 50; §9.7 p. 60; §9.9.1 p. 89; §9.9.4 p. 94; §9.10.1 p. 111; §9.11.1 p. 132; §9.11.2 p. 134 | API semantics, symmetric objects, atomics, collectives, ordering and waits |
| [3] | Open MPI, *OpenSHMEM.3* manual page | [Open MPI OpenSHMEM manual](https://docs.open-mpi.org/en/main/man-openshmem/man3/OpenSHMEM.3.html) | Function-level behavior cross-check | Names and operational descriptions used while designing the subset |
| [4] | Chapman et al., “Introducing OpenSHMEM: SHMEM for the PGAS community,” PGAS 2010 | [DOI search record](https://doi.org/10.1145/2020373.2020375) | Background | PGAS and one-sided communication context |
| [5] | Hoefler and Belli, “Scientific Benchmarking of Parallel Computing Systems: Twelve Ways to Tell the Masses When Reporting Performance Results,” SC 2015 | [ETH research record](https://www.research-collection.ethz.ch/entities/publication/3168b0c1-a308-4a57-8157-9d1764e58cd8) | Methodology | Reporting spread, uncertainty, synchronization and reproducibility |
| [6] | Serebryany and Iskhodzhanov, “ThreadSanitizer: Data Race Detection in Practice,” WBIA 2009 | [DOI](https://doi.org/10.1145/1791194.1791203) | Verification limitations | What a dynamic race detector observes and why cross-process ordering is a limitation here |
| [7] | Nagle, “Congestion Control in IP/TCP,” RFC 896, 1984; Braden, RFC 1122; Eddy, RFC 9293 | [RFC 896](https://www.rfc-editor.org/rfc/rfc896), [RFC 1122](https://www.rfc-editor.org/rfc/rfc1122), [RFC 9293](https://www.rfc-editor.org/rfc/rfc9293) | Transport discussion | TCP latency, buffering and stream behavior; used as mechanism context, not as a claim about an isolated cause |
| [8] | Birrell and Nelson, “Implementing Remote Procedure Calls,” ACM TOCS 2(1), 1984 | [DOI](https://doi.org/10.1145/2080.357392) | RPC comparison | Why moving a small answer can beat moving a large table |
| [9] | Chandra and Toueg, “Unreliable Failure Detectors for Reliable Distributed Systems,” JACM 43(2), 1996 | [DOI](https://doi.org/10.1145/226643.226647) | Failure discussion | Failure detection is a timeout-based suspicion mechanism, not perfect failure knowledge |
| [10] | Boehm, “Can Seqlocks Get Along with Programming Language Memory Models?,” MSPC 2012 | [DOI](https://doi.org/10.1145/2258996.2259014) | Coherence discussion | Why the seqlock extension is separate from the base OpenSHMEM consistency rules |

## Citation discipline

The report uses [1]-[10] only for mechanisms, specifications, and methodology.
Measured claims point to committed CSV/log files and are not presented as facts
from the literature. The raw data remain the authority for numerical values.
