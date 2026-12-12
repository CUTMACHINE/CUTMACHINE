#pragma once

// FI2 -- an output must never replace an input under another spelling.
// Canonical paths cover symbolic links; filesystem identity also covers
// hard links and case-insensitive volumes.

#include <filesystem>
#include <system_error>

namespace file_identity {

inline bool SameFile(const std::filesystem::path& first,
                     const std::filesystem::path& second) {
    if (first == second) return true;
    std::error_code firstError;
    std::error_code secondError;
    const auto resolvedFirst =
        std::filesystem::weakly_canonical(first, firstError);
    const auto resolvedSecond =
        std::filesystem::weakly_canonical(second, secondError);
    if (!firstError && !secondError && resolvedFirst == resolvedSecond)
        return true;
    std::error_code identityError;
    return std::filesystem::equivalent(first, second, identityError) &&
           !identityError;
}

}  // namespace file_identity
