// Instance-local offline coordination metadata, not a security token.
#ifndef MMRL_OFFLINE_ATTEMPT_TICKET_HPP
#define MMRL_OFFLINE_ATTEMPT_TICKET_HPP
#include <cstdint>
namespace mmrl_offline {
struct QueueTicket {
  std::uint64_t sequence = 0;
  std::uint64_t attempt = 0;
};
}  // namespace mmrl_offline
#endif
