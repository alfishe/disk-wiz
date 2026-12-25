// serve.hpp — `wtng-cli serve`.
#pragma once

#include <string>
#include <vector>

namespace wtng::server {

// Runs the server until a signal, or until nobody used it for a while. The exit code: 0 after
// a normal end, 2 for wrong arguments, 3 if a server runs already, 1 if it cannot start.
int serve(const std::vector<std::string>& args);

} // namespace wtng::server
