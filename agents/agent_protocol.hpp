#pragma once

#include "common.hpp"

namespace mre::axioma {

enum class AgentRole { Explorator, Analyticus, Falsificator, Demonstrator };

std::string roleName(AgentRole role);
std::string systemPrompt(AgentRole role);
std::string researchPrompt(AgentRole role, const std::string& topic, const std::string& prior_evidence);
// Repairs only the documented LFM3 wrapper typo (a root object followed by a
// bare object array) and otherwise returns the original untrusted response.
std::string normalizeResearchObject(const std::string& model_text, bool* repaired = nullptr);
bool isStructuredResearchObject(const std::string& model_text);
// Topic-specific executable contracts prevent a syntactically valid answer
// from entering the collaboration loop when it omits the supplied benchmark.
bool satisfiesTopicNumericContract(const std::string& model_text, const std::string& topic);

} // namespace mre::axioma
