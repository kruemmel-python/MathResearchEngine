#pragma once

#include "common.hpp"

namespace mre::axioma {

struct VerificationRunSummary {
    int queued = 0;
    int lean_attempted = 0;
    int formally_proven = 0;
    fs::path report_path;
};

// Converts untrusted agent artifacts into an auditable queue.  It never mutates
// Math_re's candidate database and never upgrades a claim without Lean.
VerificationRunSummary verifyAxiomaRun(const fs::path& run_directory, const fs::path& lean_executable);
int verificationBridgeSelftest(const fs::path& output_root);

} // namespace mre::axioma
