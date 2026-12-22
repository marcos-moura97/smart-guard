#pragma once

#include <data.hpp>
#include <optional>

/**
Detects changes of the critical flags of the fall detector, `free_fall` and `fall_detected`.
*/
class CriticalEvents final
{
private:
    struct Flags final
    {
        bool free_fall;
        bool fall_detected;

        bool operator==(const Flags&) const = default;
    };

    std::optional<Flags> _last {std::nullopt};

public:
    /// @return True if `packet` changes a critical flag compared to the previous packet
    bool changed(const PacketData& packet);

    /// Forgets the previous state, so the next packet counts as a change
    void reset(void);
};
