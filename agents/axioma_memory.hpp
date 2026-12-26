#pragma once

#include "database.hpp"

namespace mre::axioma {

struct AxiomaArtifactRecord {
    std::string role;
    std::string artifact_path;
    std::string raw_json;
    bool service_ok = false;
    bool structured = false;
    std::string backend;
    uint32_t elapsed_ms = 0;
};

// Separate persistent memory for untrusted agent artifacts.  It intentionally
// never writes to Math_re's theorem/candidate databases.
class AxiomaMemory {
    Db db_;
    fs::path output_root_;

public:
    explicit AxiomaMemory(const fs::path& database_path);
    void storeRun(const std::string& run_id, const std::string& topic, const std::string& endpoint,
                  int completed_roles, bool all_structured, const std::vector<AxiomaArtifactRecord>& artifacts);
    int64_t runCount();
    int64_t artifactCount();
    // Returns a bounded, schema-derived handoff from earlier related runs.
    // It deliberately excludes raw Lean code and treats every prior model
    // statement as untrusted until the attached verifier report supports it.
    std::string recallForTopic(const std::string& topic, size_t max_runs = 2);
};

int axiomaMemorySelftest(const fs::path& output_root);

} // namespace mre::axioma
