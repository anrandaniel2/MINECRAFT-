#include <string>
#include <string_view>

#include "obsidian/base/result.hpp"

namespace obsidian::base {

std::string Error::describe() const {
    if (code_ == ErrorCode::None) {
        return "ok";
    }
    std::string text{to_string(code_)};
    if (!message_.empty()) {
        text += ": ";
        text += message_;
    }
    return text;
}

std::string_view to_string(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::None:
            return "ok";
        case ErrorCode::InvalidArgument:
            return "invalid_argument";
        case ErrorCode::InvalidState:
            return "invalid_state";
        case ErrorCode::OutOfMemory:
            return "out_of_memory";
        case ErrorCode::NotFound:
            return "not_found";
        case ErrorCode::AlreadyExists:
            return "already_exists";
        case ErrorCode::Unsupported:
            return "unsupported";
        case ErrorCode::Disconnected:
            return "disconnected";
        case ErrorCode::Timeout:
            return "timeout";
        case ErrorCode::ProtocolViolation:
            return "protocol_violation";
        case ErrorCode::Parse:
            return "parse";
        case ErrorCode::IoFailure:
            return "io_failure";
        case ErrorCode::VulkanFailure:
            return "vulkan_failure";
        case ErrorCode::DeviceLost:
            return "device_lost";
        case ErrorCode::SurfaceLost:
            return "surface_lost";
        case ErrorCode::Cancelled:
            return "cancelled";
        case ErrorCode::BudgetExceeded:
            return "budget_exceeded";
        case ErrorCode::ParityGap:
            return "parity_gap";
    }
    return "unknown";
}

}  // namespace obsidian::base
