#include <connectivity/critical_events.hpp>

bool CriticalEvents::changed(const PacketData& packet)
{
    const Flags flags {
        .free_fall = packet.free_fall_event,
        .fall_detected = packet.fall_detected
    };
    const bool is_change {!this->_last.has_value() || *this->_last != flags};
    this->_last = flags;
    return is_change;
}

void CriticalEvents::reset(void)
{
    this->_last = std::nullopt;
}
