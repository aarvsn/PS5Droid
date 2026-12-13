# Binder re-hosting engine (v1.0.8)

`src/android/binder/` implements an **in-process** Binder-shaped RPC engine.
It is not the Android kernel Binder driver and does not claim wire
compatibility with it. The v1.0.8 work hardens the research engine with
bounded parcels, explicit object lifecycle, death notifications and a
service-manager transaction model.

## Parcel

`Parcel` is a little-endian writer/reader with:

* 4-byte alignment for int32/uint32/float/string/handles and 8-byte
  alignment for int64/uint64/double;
* bounded growth up to a configured maximum (default 1 MiB, hard ceiling
  16 MiB);
* `string8` (int32 length + bytes + NUL), `string16` (int32 UTF-16 length +
  code units + NUL), `byte_array` (int32 length + bytes), binder handles,
  ints, floats, doubles and bools;
* strict read bounds, negative/oversized length rejection, NUL-termination
  checks and latched errors (no exceptions, no partial silent success);
* `set_data_size()` for reading externally produced parcels.

## Objects, handles and lifecycle

`BinderEngine` owns:

* a service-name table (`servicemanager` is reserved handle 0);
* an object table with monotonic handles starting at 1;
* per-object refcounts (registration starts at 1);
* a bounded handle table (1024 entries) and service limit (256);
* tombstones for dead objects so later calls return `DEAD_OBJECT` rather
  than an ambiguous invalid handle; tombstones are pruned before the
  handle table reaches its limit.

`acquire_object()` increments a refcount, `release_object()` decrements it,
and the final release kills the object, removes its service name and fires
death recipients. `unregister_service()` kills explicitly. `is_alive()`,
`object_refcount()`, `object_info()`, `handle_count()` and
`death_recipient_count()` expose the lifecycle without leaking handles.

## Death notifications

`link_to_death()` registers a callback/cookie; duplicate cookies are
rejected. `unlink_to_death()` removes one. On release-to-zero or explicit
unregister, callbacks run **after** the engine lock is released, so a
callback may call back into the engine. Dead-object link/unlink/release
calls return `DEAD_OBJECT`.

## Transactions and service manager

* Request and reply sizes are capped at 1 MiB.
* Invalid handles, dead objects, missing handlers and oversized replies
  return explicit `BinderStatus` values.
* The handler runs outside the engine lock; a bounded research block
  allocator is exercised for small transactions.
* Handle 0 implements two service-manager codes:
  * `kServiceManagerPing` (0) → int32 `1`;
  * `kServiceManagerGetService` (1) → reads a `string8` service name and
    returns the handle, or `SERVICE_NOT_FOUND`.
* `transact_parcel()` wraps the vector API and rejects invalid parcels.

## Tests

`tests/test_binder_extended.cpp` covers parcel round-trips, alignment,
bounds/length failures, service registration/duplicates/limits, refcount
lifecycle, tombstones, death link/unlink/unregister callbacks, transaction
limits, parcel transactions, servicemanager ping/getService, and the
compatibility API.

## Known limitations (deferred)

* No kernel Binder driver, `/dev/binder`, ioctl protocol, binderfs or
  oneway/spawned transactions.
* No wire-format compatibility with Android's kernel Binder; this is an
  in-process RPC model.
* No file-descriptor passing (`SCM_RIGHTS`/binder fd objects), no
  scatter-gather wire buffers, no priority inheritance.
* No thread pool, no `IPCThreadState`, no `ProcessState`, no `BBinder`/
  `BpBinder` ABI.
* Death notifications are in-process callbacks, not kernel death
  recipients.
* Handlers run outside the engine lock; the engine does not own the
  `user` pointer, so callers must keep it alive for the duration of an
  in-flight transaction and must not free service state concurrently.
* No console execution or Binder-on-Orbis validation.
