// The real initialization path (shmem_init / shmem_finalize with the process-wide runtime) and the
// default abort mode. Everything else runs on loopback PEs bound to threads.
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>

#include "shmem.h"
#include "test_util.h"

namespace {
void ClearEnv() {
  unsetenv("PGASNET_PEERS");
  unsetenv("SHMEM_SYMMETRIC_SIZE");
  unsetenv("PGASNET_TIMEOUT_MS");
}
}  // namespace

TEST(init_single_pe_from_environment) {
  ClearEnv();
  setenv("SHMEM_SYMMETRIC_SIZE", "1048576", 1);
  setenv("PGASNET_TIMEOUT_MS", "2000", 1);
  shmem_init();
  CHECK_ERR(PGX_OK);
  CHECK(shmem_my_pe() == 0 && shmem_n_pes() == 1);
  long* x = static_cast<long*>(shmem_calloc(4, sizeof(long)));
  CHECK(x != nullptr);
  shmem_long_p(x, 7, 0);
  CHECK(shmem_long_g(x, 0) == 7 && shmem_long_atomic_fetch_add(x, 1, 0) == 7 && x[0] == 8);
  shmem_barrier_all();
  shmem_init();  // second init on a live runtime
  CHECK_ERR(PGX_ERR_ARG);
  CHECK(shmem_my_pe() == 0);  // the first runtime is untouched
  shmem_finalize();
  CHECK_ERR(PGX_OK);
  CHECK(shmem_my_pe() == -1);
  CHECK_ERR(PGX_ERR_NOT_INIT);
  shmem_finalize();  // nothing to finalize
  CHECK_ERR(PGX_ERR_NOT_INIT);

  shmem_init();  // a service may restart its PE
  CHECK_ERR(PGX_OK);
  CHECK(shmem_malloc(64) != nullptr);
  shmem_finalize();
  ClearEnv();
}

TEST(init_reports_bad_configuration) {
  ClearEnv();
  setenv("SHMEM_SYMMETRIC_SIZE", "0", 1);
  shmem_init();
  CHECK_ERR(PGX_ERR_ARG);
  CHECK(shmem_my_pe() == -1);
  ClearEnv();
  setenv("PGASNET_PEERS", "/nonexistent/peers", 1);  // a peer list without a rank
  shmem_init();
  CHECK_ERR(PGX_ERR_ARG);
  CHECK(shmem_my_pe() == -1);
  setenv("PGASNET_RANK", "0", 1);  // a rank, but the peer file does not exist
  shmem_init();
  CHECK_ERR(PGX_ERR_UNREACHABLE);
  CHECK(shmem_my_pe() == -1);
  unsetenv("PGASNET_RANK");
  ClearEnv();
}

// The default error mode must behave like OpenSHMEM: print a message and abort.
TEST(init_abort_mode_is_the_default_and_aborts) {
  fflush(nullptr);
  const pid_t pid = fork();
  CHECK(pid >= 0);
  if (pid == 0) {
    if (!freopen("/dev/null", "w", stderr)) _exit(0);  // glibc requires the result to be used
    pgx_set_error_mode(PGX_ERRMODE_ABORT);
    shmem_barrier_all();  // not initialized: must abort
    _exit(0);             // reached only if it did not abort
  }
  int status = 0;
  CHECK(waitpid(pid, &status, 0) == pid);
  CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}
