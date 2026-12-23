#include "reference_numbers.hpp"

#include <array>
#include <chrono>

namespace chf {

namespace {
// One step, so that two CHFs on one Valkey cannot both start the counter.
constexpr const char* kNextNumberScript = R"(
if redis.call('EXISTS', KEYS[1]) == 0 then
    redis.call('SET', KEYS[1], ARGV[1])
end
return redis.call('INCR', KEYS[1])
)";
} // namespace

long long next_reference_number(nf_config::RedisRouter& redis, const std::string& key) {
    const auto now = std::chrono::duration_cast<std::chrono::microseconds>(
                         std::chrono::system_clock::now().time_since_epoch())
                         .count();
    const std::array<std::string, 1> keys{key};
    const std::array<std::string, 1> args{std::to_string(now)};
    return redis.with([&](auto& r) {
        return r.template eval<long long>(
            kNextNumberScript, keys.begin(), keys.end(), args.begin(), args.end());
    });
}

} // namespace chf
