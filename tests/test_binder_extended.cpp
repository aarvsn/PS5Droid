// PS5Droid - Binder parcel and transaction tests.
#include "test_framework.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "android/binder/binder_engine.h"
#include "android/binder/parcel.h"

using namespace ps5droid::android;

namespace {

std::vector<uint8_t> echo_handler(uint32_t, const std::vector<uint8_t>& in_data, void*) {
    return in_data;
}

struct DeathState {
    int count = 0;
    uint32_t last_handle = 0;
    uint32_t last_cookie = 0;
};

void death_callback(void* user, uint32_t cookie, uint32_t handle) {
    auto* state = static_cast<DeathState*>(user);
    state->count++;
    state->last_cookie = cookie;
    state->last_handle = handle;
}

} // namespace

PS5DROID_TEST(parcel_roundtrip_all_types) {
    Parcel parcel(64, 4096);
    CHECK_MSG(parcel.write_int32(-7), "write int32");
    CHECK_MSG(parcel.write_int64(0x1122334455667788ll), "write int64");
    CHECK_MSG(parcel.write_float(1.5f), "write float");
    CHECK_MSG(parcel.write_double(2.25), "write double");
    CHECK_MSG(parcel.write_bool(true), "write bool");
    CHECK_MSG(parcel.write_string8("binder"), "write string8");
    CHECK_MSG(parcel.write_string16(u"hello"), "write string16");
    const uint8_t bytes[] = {1, 2, 3, 4};
    CHECK_MSG(parcel.write_byte_array(bytes, sizeof(bytes)), "write byte array");
    CHECK_MSG(parcel.write_binder_handle(42), "write handle");
    CHECK_MSG(parcel.ok(), "parcel must be valid");
    CHECK_MSG(parcel.data_size() > 0, "parcel data size");

    CHECK_MSG(parcel.set_data_size(parcel.data_size()), "rewind parcel");
    int32_t i32 = 0;
    int64_t i64 = 0;
    float f = 0;
    double d = 0;
    bool b = false;
    std::string s8;
    std::u16string s16;
    uint8_t out[4] = {0};
    uint32_t handle = 0;
    CHECK_MSG(parcel.read_int32(&i32) && i32 == -7, "read int32");
    CHECK_MSG(parcel.read_int64(&i64) && i64 == 0x1122334455667788ll, "read int64");
    CHECK_MSG(parcel.read_float(&f) && f == 1.5f, "read float");
    CHECK_MSG(parcel.read_double(&d) && d == 2.25, "read double");
    CHECK_MSG(parcel.read_bool(&b) && b, "read bool");
    CHECK_MSG(parcel.read_string8(&s8) && s8 == "binder", "read string8");
    CHECK_MSG(parcel.read_string16(&s16) && s16 == u"hello", "read string16");
    CHECK_MSG(parcel.read_byte_array(out, sizeof(out)) && std::memcmp(out, bytes, 4) == 0,
              "read byte array");
    CHECK_MSG(parcel.read_binder_handle(&handle) && handle == 42, "read handle");
    CHECK_MSG(parcel.ok(), "parcel must remain valid");
}

PS5DROID_TEST(parcel_rejects_out_of_bounds_and_bad_lengths) {
    Parcel small(64, 64);
    CHECK_MSG(!small.write_string8(std::string(200, 'x')), "oversized string accepted");
    CHECK_MSG(!small.ok(), "error must latch");
    CHECK_MSG(!small.write_int32(1), "write after error must fail");

    Parcel negative(128, 128);
    CHECK_MSG(negative.write_int32(-1), "write negative length");
    CHECK_MSG(negative.set_data_size(4), "set size");
    std::string text;
    CHECK_MSG(!negative.read_string8(&text), "negative string length accepted");

    Parcel oversized(128, 128);
    CHECK_MSG(oversized.write_int32(1000), "write oversized length");
    CHECK_MSG(oversized.set_data_size(4), "set size");
    CHECK_MSG(!oversized.read_string8(&text), "oversized string length accepted");

    Parcel missing_nul(128, 128);
    CHECK_MSG(missing_nul.write_int32(3), "write length");
    CHECK_MSG(missing_nul.write_from("abc", 3), "write payload");
    CHECK_MSG(missing_nul.set_data_size(missing_nul.data_size()), "rewind");
    CHECK_MSG(!missing_nul.read_string8(&text), "missing NUL accepted");

    Parcel truncated(128, 128);
    CHECK_MSG(truncated.write_string8("hello"), "write string");
    CHECK_MSG(truncated.set_data_size(truncated.data_size() - 1), "truncate");
    CHECK_MSG(!truncated.read_string8(&text), "truncated string accepted");

    Parcel read_past(64, 64);
    CHECK_MSG(read_past.write_int32(7), "write int");
    CHECK_MSG(read_past.set_data_size(4), "set size");
    int32_t value = 0;
    CHECK_MSG(read_past.read_int32(&value) && value == 7, "read int");
    CHECK_MSG(!read_past.read_int32(&value), "read past the data size accepted");

    Parcel null_write(64, 64);
    CHECK_MSG(!null_write.write_from(nullptr, 1), "null write accepted");
    Parcel too_large(64, 64);
    CHECK_MSG(!too_large.set_data_size(65), "oversized data size accepted");

    Parcel bad16(128, 128);
    CHECK_MSG(bad16.write_int32(2), "write string16 length");
    const char16_t units[2] = {u'a', u'b'};
    CHECK_MSG(bad16.write_from(units, sizeof(units)), "write string16 payload");
    CHECK_MSG(bad16.set_data_size(bad16.data_size()), "rewind");
    std::u16string out16;
    CHECK_MSG(!bad16.read_string16(&out16), "string16 without terminator accepted");
}

PS5DROID_TEST(binder_service_lifecycle_and_death_notifications) {
    BinderEngine engine;
    uint32_t handle = 0;
    CHECK_MSG(engine.register_service_checked("svc.lifecycle", echo_handler, nullptr, &handle) ==
                  BinderStatus::kOk,
              "registration failed");
    CHECK_MSG(handle > 0, "invalid handle");
    uint32_t duplicate = 0;
    CHECK_MSG(engine.register_service_checked("svc.lifecycle", echo_handler, nullptr, &duplicate) ==
                  BinderStatus::kServiceExists,
              "duplicate registration must report SERVICE_EXISTS");
    CHECK_MSG(duplicate == handle, "duplicate registration must return the existing handle");
    CHECK_MSG(engine.register_service_checked("bad name!", echo_handler, nullptr, &duplicate) ==
                  BinderStatus::kInvalidName,
              "invalid name accepted");
    CHECK_MSG(engine.register_service_checked("svc.null", nullptr, nullptr, &duplicate) ==
                  BinderStatus::kInvalidArgument,
              "null handler accepted");
    CHECK_MSG(engine.lookup_service("svc.lifecycle") == handle, "lookup mismatch");
    CHECK_MSG(engine.is_alive(handle), "service must be alive");
    CHECK_MSG(engine.object_refcount(handle) == 1, "initial refcount mismatch");
    CHECK_MSG(engine.handle_count() == 1, "handle count mismatch");
    BinderObjectInfo info{};
    CHECK_MSG(engine.object_info(handle, &info) && info.name == "svc.lifecycle" && info.alive,
              "object info mismatch");

    uint32_t refcount = 0;
    CHECK_MSG(engine.acquire_object(handle, &refcount) == BinderStatus::kOk && refcount == 2,
              "acquire mismatch");
    CHECK_MSG(engine.release_object(handle, &refcount) == BinderStatus::kOk && refcount == 1,
              "release mismatch");

    DeathState death;
    DeathRecipient recipient{7, death_callback, &death};
    CHECK_MSG(engine.link_to_death(handle, recipient) == BinderStatus::kOk, "link to death failed");
    CHECK_MSG(engine.death_recipient_count(handle) == 1, "death recipient count mismatch");
    CHECK_MSG(engine.release_object(handle, &refcount) == BinderStatus::kOk && refcount == 0,
              "final release mismatch");
    CHECK_MSG(death.count == 1 && death.last_cookie == 7 && death.last_handle == handle,
              "death notification mismatch");
    CHECK_MSG(!engine.is_alive(handle), "dead object reported alive");
    CHECK_MSG(engine.handle_count() == 0, "dead handle counted as live");
    CHECK_MSG(engine.lookup_service("svc.lifecycle") == 0, "dead service still looked up");
    CHECK_MSG(engine.object_refcount(handle) == 0, "dead object refcount mismatch");
    CHECK_MSG(engine.transact(handle, 1, {}, nullptr) == false,
              "transaction on dead object succeeded");
    BinderTransactionInfo tx_info;
    CHECK_MSG(engine.transact_checked(handle, 1, {}, nullptr, &tx_info) ==
                  BinderStatus::kDeadObject,
              "dead transaction status mismatch");
    CHECK_MSG(engine.link_to_death(handle, recipient) == BinderStatus::kDeadObject,
              "link to dead object must fail");
    CHECK_MSG(engine.unlink_to_death(handle, 7) == BinderStatus::kDeadObject,
              "unlink from dead object must fail");
    CHECK_MSG(engine.release_object(handle, &refcount) == BinderStatus::kDeadObject,
              "release of dead object must fail");
}

PS5DROID_TEST(binder_death_unlink_and_unregister) {
    BinderEngine engine;
    uint32_t handle = 0;
    CHECK_MSG(engine.register_service_checked("svc.death", echo_handler, nullptr, &handle) ==
                  BinderStatus::kOk,
              "registration failed");
    DeathState death;
    DeathRecipient recipient{11, death_callback, &death};
    CHECK_MSG(engine.link_to_death(handle, recipient) == BinderStatus::kOk, "link failed");
    CHECK_MSG(engine.link_to_death(handle, recipient) == BinderStatus::kInvalidArgument,
              "duplicate cookie accepted");
    CHECK_MSG(engine.unlink_to_death(handle, 11) == BinderStatus::kOk, "unlink failed");
    CHECK_MSG(engine.death_recipient_count(handle) == 0, "unlink left a recipient");
    CHECK_MSG(engine.unlink_to_death(handle, 11) == BinderStatus::kInvalidArgument,
              "unknown cookie accepted");
    CHECK_MSG(engine.link_to_death(handle, recipient) == BinderStatus::kOk, "relink failed");
    CHECK_MSG(engine.unregister_service("svc.death") == BinderStatus::kOk, "unregister failed");
    CHECK_MSG(death.count == 1 && death.last_cookie == 11 && death.last_handle == handle,
              "unregister death notification mismatch");
    CHECK_MSG(engine.unregister_service("svc.death") == BinderStatus::kServiceNotFound,
              "double unregister accepted");
    CHECK_MSG(engine.unregister_service("servicemanager") == BinderStatus::kServiceNotFound,
              "service manager must not be unregistered");
}

PS5DROID_TEST(binder_transactions_parcels_and_limits) {
    BinderEngine engine;
    uint32_t handle = 0;
    CHECK_MSG(engine.register_service_checked("svc.echo", echo_handler, nullptr, &handle) ==
                  BinderStatus::kOk,
              "registration failed");

    const std::vector<uint8_t> request = {'P', 'S', '5'};
    std::vector<uint8_t> reply;
    BinderTransactionInfo info;
    CHECK_MSG(engine.transact_checked(handle, 5, request, &reply, &info) == BinderStatus::kOk,
              "transaction failed");
    CHECK_MSG(reply == request, "reply mismatch");
    CHECK_MSG(info.handled && info.request_size == 3 && info.reply_size == 3 &&
                  info.target_handle == handle && info.code == 5,
              "transaction info mismatch");

    std::vector<uint8_t> too_large(BinderEngine::kMaxTransactionBytes + 1, 0);
    CHECK_MSG(engine.transact_checked(handle, 1, too_large, &reply, &info) ==
                  BinderStatus::kTransactionTooLarge,
              "oversized transaction accepted");
    CHECK_MSG(!info.handled, "oversized transaction reported as handled");
    CHECK_MSG(engine.transact_checked(9999, 1, {}, &reply, &info) == BinderStatus::kInvalidHandle,
              "invalid handle accepted");

    Parcel parcel_request(64, 4096);
    CHECK_MSG(parcel_request.write_string8("parcel-payload"), "write parcel");
    Parcel parcel_reply(64, 4096);
    CHECK_MSG(engine.transact_parcel(handle, 9, parcel_request, &parcel_reply, &info) ==
                  BinderStatus::kOk,
              "parcel transaction failed");
    CHECK_MSG(parcel_reply.set_data_size(parcel_reply.data_size()), "rewind reply");
    std::string echoed;
    CHECK_MSG(parcel_reply.read_string8(&echoed) && echoed == "parcel-payload",
              "parcel reply mismatch");

    Parcel bad_request(64, 64);
    bad_request.write_string8(std::string(200, 'x'));
    CHECK_MSG(engine.transact_parcel(handle, 9, bad_request, &parcel_reply, &info) ==
                  BinderStatus::kInvalidParcel,
              "invalid parcel accepted");
}

PS5DROID_TEST(binder_service_manager_transactions) {
    BinderEngine engine;
    uint32_t handle = 0;
    CHECK_MSG(engine.register_service_checked("svc.manager", echo_handler, nullptr, &handle) ==
                  BinderStatus::kOk,
              "registration failed");

    std::vector<uint8_t> reply;
    BinderTransactionInfo info;
    CHECK_MSG(engine.transact_checked(0, BinderEngine::kServiceManagerPing, {}, &reply, &info) ==
                  BinderStatus::kOk,
              "service manager ping failed");
    Parcel ping_reply(64, 4096);
    CHECK_MSG(ping_reply.write_from(reply.data(), reply.size()), "write ping reply");
    CHECK_MSG(ping_reply.set_data_size(reply.size()), "rewind ping reply");
    int32_t ping = 0;
    CHECK_MSG(ping_reply.read_int32(&ping) && ping == 1, "ping reply mismatch");

    Parcel get_request(64, 4096);
    CHECK_MSG(get_request.write_string8("svc.manager"), "write getService request");
    Parcel get_reply(64, 4096);
    CHECK_MSG(engine.transact_parcel(0, BinderEngine::kServiceManagerGetService, get_request,
                                     &get_reply, &info) == BinderStatus::kOk,
              "getService failed");
    CHECK_MSG(get_reply.set_data_size(get_reply.data_size()), "rewind getService reply");
    int32_t resolved = 0;
    CHECK_MSG(get_reply.read_int32(&resolved) && static_cast<uint32_t>(resolved) == handle,
              "getService reply mismatch");

    Parcel missing_request(64, 4096);
    CHECK_MSG(missing_request.write_string8("svc.missing"), "write missing request");
    CHECK_MSG(engine.transact_parcel(0, BinderEngine::kServiceManagerGetService, missing_request,
                                     &get_reply, &info) == BinderStatus::kServiceNotFound,
              "missing service resolved");
    CHECK_MSG(engine.transact_checked(0, 99, {}, &reply, &info) == BinderStatus::kInvalidCode,
              "invalid service manager code accepted");
}

PS5DROID_TEST(binder_service_table_limits) {
    BinderEngine engine;
    size_t registered = 0;
    for (size_t i = 0; i < BinderEngine::kMaxServices + 16; ++i) {
        uint32_t handle = 0;
        BinderStatus status = engine.register_service_checked("svc.limit." + std::to_string(i),
                                                              echo_handler, nullptr, &handle);
        if (status == BinderStatus::kOk)
            ++registered;
        else
            CHECK_MSG(status == BinderStatus::kTooManyServices, "unexpected limit status");
    }
    CHECK_MSG(registered == BinderEngine::kMaxServices, "service limit mismatch");
    CHECK_MSG(engine.registered_service_count() == BinderEngine::kMaxServices,
              "registered count mismatch");
    std::string too_long(BinderEngine::kMaxNameLength + 1, 'a');
    uint32_t handle = 0;
    CHECK_MSG(engine.register_service_checked(too_long, echo_handler, nullptr, &handle) ==
                  BinderStatus::kInvalidName,
              "overlong service name accepted");
    CHECK_MSG(engine.register_service("bad name", echo_handler) == 0,
              "compatibility API accepted an invalid name");
    CHECK_MSG(engine.lookup_service("servicemanager") == 0,
              "service manager lookup must remain handle 0");
}
