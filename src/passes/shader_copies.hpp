#pragma once

#include <unknwn.h>
#include <wrl/client.h>
#include <cstddef>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <unordered_map>
#include <utility>

namespace phantom_fx
{
// The game's pixel shaders a feature draws in place of, by which of its variants each is: every live copy, as game_shaders keeps
// its rows', since the game may create one shader's code more than once and draw with an older copy after a newer one. Each copy is
// held, so its address is not reused for another shader, until clear.
class ShaderCopies
{
public:
    void created(IUnknown* shader, std::size_t variant)
    {
        const std::unique_lock lock(mutex);
        copies.try_emplace(shader, Microsoft::WRL::ComPtr<IUnknown>(shader), variant);
    }

    std::optional<std::size_t> variantOf(IUnknown* shader) const
    {
        const std::shared_lock lock(mutex);
        const auto found = copies.find(shader);
        if (found == copies.end()) return std::nullopt;

        return found->second.second;
    }

    // Lets every copy go; only when no Direct3D work can run (device teardown, unload).
    void clear() noexcept
    {
        const std::unique_lock lock(mutex);
        copies.clear();
    }

private:
    mutable std::shared_mutex mutex;
    std::unordered_map<IUnknown*, std::pair<Microsoft::WRL::ComPtr<IUnknown>, std::size_t>> copies;
};
}
