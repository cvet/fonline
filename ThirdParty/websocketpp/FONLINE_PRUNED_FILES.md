FOnline ThirdParty pruning notes

This vendored copy is intentionally trimmed for the engine build. When updating
from upstream, remove these paths again after copying the new version.

Removed paths:
- cmake/
- docs/
- examples/
- test/
- tutorials/
- .gitignore
- CMakeLists.txt
- Doxyfile
- SConstruct

Local changes:

The vendored release is 0.8.2, the newest one published upstream. It does not
compile with the current Asio and with C++20, so the copy carries a local port.
Each edit that changes the code is marked `(FOnline Patch)` with its reason;
reapply all of them after copying another version.

- Asio port (`common/asio.hpp`, `transport/asio/`): `io_service` became
  `io_context`, `strand.wrap()` became `bind_executor()`, member `post()` became
  `asio::post()`, `expires_from_now()` became `expiry()`, and the resolver query
  and iterator became `results_type`. The renames are too many to mark one by
  one, so each file has one marker at its first `io_context`. Names and comments
  follow the rename: `get_io_context()`, `restart()`, `invalid_host_context`, and
  the comments of `roles/server_endpoint.hpp` and `transport/{debug,iostream,stub}`.
- C++20 names (`endpoint.hpp`, `logger/basic.hpp`, `roles/server_endpoint.hpp`):
  constructors and destructors are named without template arguments.
- Warning-free builds (`common/md5.hpp`, `sha1/sha1.hpp`, `frame.hpp`,
  `processors/hybi13.hpp`, `transport/asio/connection.hpp`): explicit narrowing
  casts and `if constexpr` for constant conditions.
- Output pacing (`connection.hpp`, `impl/connection_impl.hpp`):
  `set_output_drained_handler()` reports that the write queue became empty.
  Upstream offers only a byte count to poll, and the server transport needs the
  event to keep one batch in flight.
- Accept retry (`roles/server_endpoint.hpp`): after a failed accept the next
  attempt waits 500 ms. Upstream restarts at once and spins while the process is
  out of descriptors. The failure of a restart is reported with its own error
  instead of the previous one.
