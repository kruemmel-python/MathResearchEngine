#pragma once

#include "common.hpp"

namespace mre::axioma {

struct LiteRtRequest {
    std::string system_prompt;
    std::string user_prompt;
    int max_output_tokens = 768;
};

struct LiteRtResponse {
    bool ok = false;
    std::string text;
    std::string backend;
    uint32_t elapsed_ms = 0;
    std::string error;
};

// A deliberately narrow client for the project-local LiteRT service.  It sends
// only text and never routes a research request to a cloud provider.
class LiteRtBackend {
    std::string endpoint_;
    uint32_t timeout_ms_ = 1'800'000;
    // mockfile:// is a deliberately local, deterministic transport used by
    // regression tests.  It exercises the same coordinator and revision
    // protocol as a LiteRT response, without adding a second test-only path.
    mutable std::vector<LiteRtResponse> scripted_responses_;
    mutable size_t next_scripted_response_ = 0;

public:
    explicit LiteRtBackend(std::string endpoint = "http://127.0.0.1:9381");
    void setTimeoutMs(uint32_t timeout_ms) { timeout_ms_ = timeout_ms; }
    const std::string& endpoint() const { return endpoint_; }
    LiteRtResponse infer(const LiteRtRequest& request) const;
};

std::string jsonEscape(const std::string& value);

} // namespace mre::axioma
