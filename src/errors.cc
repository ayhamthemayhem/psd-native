#include "errors.h"

#include <new>

namespace psdnative {

ErrorInfo describe(std::exception_ptr error) noexcept {
  try {
    if (!error) return {"internal", "Unknown native error", ""};
    try {
      std::rethrow_exception(error);
    } catch (const PsdError& e) {
      return {to_string(e.code()), e.what(), e.layer_path()};
    } catch (const std::bad_alloc&) {
      return {"too_large", "Ran out of memory: the template or artwork is too large for this machine.", ""};
    } catch (const std::exception& e) {
      std::string message = e.what();
      return {"internal", message.empty() ? "Unknown native error" : message, ""};
    } catch (...) {
      return {"internal", "Unknown native error", ""};
    }
  } catch (...) {
    // Copying the message ran out of memory. These strings fit libc++/libstdc++'s inline buffer.
    return {"too_large", "Ran out of memory.", ""};
  }
}

}  // namespace psdnative
