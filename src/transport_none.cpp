/* Builds without a built-in transport: hosts must pass a fetch callback. */
#include "internal.hpp"

namespace mmrl {

bool builtin_transport_available() { return false; }
bool builtin_transport_binds_source_address() { return false; }

mmrl_status builtin_fetch(void *, const char *, mmrl_fetch_sink *sink) {
    mmrl_fetch_sink_set_error(sink, "this build has no built-in transport");
    return MMRL_ERR_FETCH;
}

}  // namespace mmrl
