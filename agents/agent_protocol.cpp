#include "agent_protocol.hpp"
#include "software_json.hpp"

#include <regex>
#include <set>

namespace mre::axioma {

namespace {
bool containsCaseInsensitive(const std::string& text, const std::string& needle) {
    return std::search(text.begin(), text.end(), needle.begin(), needle.end(),
        [](char left, char right) { return std::tolower(static_cast<unsigned char>(left)) == std::tolower(static_cast<unsigned char>(right)); }) != text.end();
}

bool isProperTimeTopicText(const std::string& topic) {
    return containsCaseInsensitive(topic, "Eigenzeit") || containsCaseInsensitive(topic, "proper time") ||
           containsCaseInsensitive(topic, "Zeitdifferenz") || containsCaseInsensitive(topic, "Uhrendifferenz") ||
           containsCaseInsensitive(topic, "ideale Uhren");
}

bool isProperTimeBoundTopicText(const std::string& topic) {
    return isProperTimeTopicText(topic) &&
        (containsCaseInsensitive(topic, "obere Schranke") || containsCaseInsensitive(topic, "höchste Geschwindigkeit") ||
         containsCaseInsensitive(topic, "hoechste Geschwindigkeit") || containsCaseInsensitive(topic, "nur die Gesamtdauer"));
}

bool requiresProfileComparison(const std::string& topic) {
    return isProperTimeTopicText(topic) &&
        (containsCaseInsensitive(topic, "Rundreisen gleicher Gesamtdauer") ||
         containsCaseInsensitive(topic, "different velocity profiles") ||
         containsCaseInsensitive(topic, "unterschiedlichen Geschwindigkeitsprofilen"));
}

bool hasLeanDeclaration(const std::string& source) {
    const std::string compact = " " + source + " ";
    return compact.find(" theorem ") != std::string::npos || compact.find(" lemma ") != std::string::npos ||
           compact.find("\ntheorem ") != std::string::npos || compact.find("\nlemma ") != std::string::npos;
}
}

std::string roleName(AgentRole role) {
    switch (role) {
        case AgentRole::Explorator: return "EXPLORATOR";
        case AgentRole::Analyticus: return "ANALYTICUS";
        case AgentRole::Falsificator: return "FALSIFICATOR";
        case AgentRole::Demonstrator: return "DEMONSTRATOR";
    }
    return "UNKNOWN";
}

std::string systemPrompt(AgentRole role) {
    const std::string shared =
        "You are one role in MRE AXIOMA, a local mathematical research system. "
        "Return one valid JSON object only, no Markdown and no prose outside JSON. "
        "A claim is never proven by your response. Use status 'proposal', 'counterexample', "
        "'inconclusive', or 'proof_sketch'. Never invent experimental results. "
        "If a LOCKED_CANDIDATE is supplied, preserve its statement character-for-character in every object; "
        "you may only test, refute, or prove that candidate. If Math_re source candidates are supplied, choose one "
        "by its exact id and preserve that id throughout the team hand-off. A discovery-N declaration is indexed source material, "
        "not a proven theorem: never call it already established unless Lean has accepted an explicit proof. ";
    switch (role) {
        case AgentRole::Explorator:
            return shared + "You propose one promising, testable mathematical relationship. Preserve an explicit formula exactly. "
                            "Never list example inputs or test points; write one short summary and one candidate only. "
                            "When the topic supplies a known identity, do not repeat it: construct one derived variant (for example a weighted, powered, shifted, or recurrence form). "
                            "You never submit Lean source: use verification_request none and lean_code empty.";
        case AgentRole::Analyticus:
            return shared + "You refine the prior candidate into one precise, machine-testable statement; do not replace it with a different claim. Use local verification feedback when present. "
                            "You never submit Lean source: use verification_request none and lean_code empty.";
        case AgentRole::Falsificator:
            return shared + "You try to refute the prior candidate using the local verification feedback. Use counterexample only when you give a concrete input and unequal values; otherwise report inconclusive. "
                            "You never submit Lean source: use verification_request none and lean_code empty.";
        case AgentRole::Demonstrator:
            return shared + "You build only on locally surviving prior candidates and draft a complete executable Lean source when possible; never call it a proof before Lean verifies it. A comment is not Lean code.";
    }
    return shared;
}

std::string researchPrompt(AgentRole role, const std::string& topic, const std::string& prior_evidence) {
    std::string prompt = "Research topic:\n" + topic + "\n\n";
    if (!prior_evidence.empty()) prompt += "Prior role artifacts (untrusted):\n" + prior_evidence + "\n\n";
    prompt += "Your role field MUST be exactly \"" + roleName(role) + "\"; do not use a status word there. "
              "Return this JSON schema: {\"role\":\"" + roleName(role) +
              "\",\"status\":\"proposal|counterexample|inconclusive|proof_sketch\","
              "\"summary\":\"...\",\"research_kind\":\"baseline_analysis|derived_variant\",\"parent_statement\":\"...\",\"math_re_candidate_id\":\"mre-candidate-N, proposal-N, source-N, discovery-N, or empty if no dossier was supplied\",\"objects\":[{\"id\":\"...\",\"statement\":\"...\","
              "\"domain\":\"...\",\"assumptions\":[\"...\"],\"verification_request\":\"numeric|lean|none\","
              "\"numeric_lhs\":\"optional expression over x,y for numeric testing\",\"numeric_rhs\":\"optional expression over x,y for numeric testing\","
              "\"lean_code\":\"optional complete Lean 4 source, only for a demonstrator proof sketch\"}]}. "
              "All fields shown in this schema are mandatory. Use exactly one object and keep summary below 180 characters. "
              "research_kind must be derived_variant only when the statement differs materially from parent_statement; otherwise use baseline_analysis. "
              "When a Math_re evidence dossier is present, math_re_candidate_id must be one of its ids; do not invent an id. "
              "For any source-N, discovery-N, or proposal-N item, the object statement itself MUST name a selected source declaration verbatim and must not contain partial Lean such as 'by ...'. "
              "Only a staged source-N item may enter Lean. A discovery-N item is valid source provenance for research, but is not Lean-ready. Only DEMONSTRATOR may use verification_request lean or nonempty lean_code. "
              "If DEMONSTRATOR_FORMAL_SOURCE is supplied, DEMONSTRATOR must use that exact source-N id rather than the preceding proposal-N; it is the only permitted Lean hand-off for that proposal. "
              "Do not enumerate test values, give derivations, or add explanatory text outside the JSON. For a numeric request, "
              "provide both numeric_lhs and numeric_rhs in Math_re syntax. Use x for ordinary one-variable claims; for a natural-number "
              "finite sum use n and exactly the form sum_{i=1}^n(<expression using i>), for example sum_{i=1}^n(2i-1). "
              "The executable numeric grammar has only x, y, n, i, integers, +, -, *, /, ^, parentheses, sqrt, and at most one sum_{i=1}^n. "
              "Never use indexed variables (x_i), z, j, k, arrays, nested sums, or informal ellipses in a numeric candidate. "
              "If the topic requires notation outside this grammar, set verification_request to none rather than claiming a numerical check. "
              "For a proper-time topic, encode the stated test case numerically with dimensionless speeds and sqrt(1-(v/c)^2); "
              "do not write units such as s inside numeric_lhs or numeric_rhs. "
              "A FALSIFICATOR may set status counterexample only if the summary states a concrete failing input and unequal values. "
              "If the FALSIFICATOR finds no unequal values, it MUST use status inconclusive, preserve the locked candidate in its one object, "
              "and submit the same numeric test as an attempted falsification; do not narrate a search or claim the theorem is proven. "
              "Do not claim FORMALLY_PROVEN.";
    const bool source_agenda = prior_evidence.find("Source-guided formal work items") != std::string::npos;
    const bool proposal_agenda = prior_evidence.find("Native Math_re structural proposals") != std::string::npos;
    if (source_agenda && role != AgentRole::Demonstrator) {
        prompt += proposal_agenda
                  ? " This is a native Math_re proposal review. Select the locked proposal-N and examine exactly the source relation stated in it; do not replace it with a discovery-N item. "
                  : " This is a source-agenda triage task. If a Broad Math_re discovery dossier is supplied, EXPLORATOR MUST select one discovery-N item and develop a nontrivial derived variant; ";
        prompt += proposal_agenda
                  ? "ANALYTICUS and FALSIFICATOR must preserve the locked proposal id. State one short derived research question or boundary for its named sources, "
                  : "ANALYTICUS and FALSIFICATOR must preserve the locked selected id. Otherwise select one listed source-N id. State one short derived research question or boundary for it, ";
        prompt += "and use verification_request=none with numeric_lhs=\"\", numeric_rhs=\"\", and lean_code=\"\". "
                  "Do not copy, invent, or submit Lean source; the source formalizer owns executable Lean.";
    }
    if (source_agenda && role == AgentRole::Demonstrator) {
        prompt += " This is an open source-formalization task. Select one source-N id and state the exact corollary goal. "
                  "Unless a complete proof fits without omission, use verification_request=none with empty numeric and Lean fields; "
                  "the scheduled Math_re source formalizer will use the canonical worklist scaffold rather than a truncated copy.";
    }
    if (isProperTimeTopicText(topic)) {
        prompt += " Physics constraint: for piecewise-constant velocities in A's frame, the exact clock difference is "
                  "Delta_tau_A_minus_B=sum_i dt_i*(1-sqrt(1-(v_i/c)^2)); return closure requires sum_i(v_i*dt_i)=0. "
                  "Derivation constraint: each moving segment has dTau_i=dt_i*sqrt(1-(v_i/c)^2), never dt_i/sqrt(...); that would reverse time dilation. "
                  "This is the A-B difference, not B's proper time alone. Use exactly verification_request=\"numeric\" and leave lean_code empty unless you have an actual Lean theorem. ";
        if (isProperTimeBoundTopicText(topic)) {
            prompt += " This is a SHARP-BOUND task. The required statement is Delta_tau_A_minus_B <= T*(1-sqrt(1-u^2)). "
                      "Use a 10-second closed trip. EXPLORATOR and DEMONSTRATOR must verify equality for two 5-second segments at +u and -u. "
                      "ANALYTICUS must show a 2.5-second +u, 5-second rest, 2.5-second -u trip is strictly below the same bound. "
                      "FALSIFICATOR must refute the false competing claim that every same-T, same-u trip reaches the bound. ";
            if (role == AgentRole::Explorator) prompt += "Use numeric_lhs=10-(5*sqrt(1-0.6^2)+5*sqrt(1-(-0.6)^2)) and numeric_rhs=10*(1-sqrt(1-0.6^2)).";
            else if (role == AgentRole::Analyticus) prompt += "Use numeric_lhs=10-(2.5*sqrt(1-0.6^2)+5+2.5*sqrt(1-(-0.6)^2)) and numeric_rhs=5*(1-sqrt(1-0.6^2)).";
            else if (role == AgentRole::Falsificator) prompt += "Use numeric_lhs=10-(2.5*sqrt(1-0.6^2)+5+2.5*sqrt(1-(-0.6)^2)) and numeric_rhs=10*(1-sqrt(1-0.6^2)); these are unequal.";
            else prompt += "Use numeric_lhs=10-(5*sqrt(1-0.8^2)+5*sqrt(1-(-0.8)^2)) and numeric_rhs=10*(1-sqrt(1-0.8^2)).";
        } else if (role == AgentRole::Explorator) {
            prompt += "Your distinct baseline check is numeric_lhs=10-(5*sqrt(1-0.6^2)+5*sqrt(1-(-0.6)^2)) and numeric_rhs=2.";
        } else if (role == AgentRole::Analyticus) {
            prompt += "Your independent subdivision check is numeric_lhs=5*(1-sqrt(1-0.6^2)) and numeric_rhs=2*(1-sqrt(1-0.6^2))+3*(1-sqrt(1-0.6^2)).";
        } else if (role == AgentRole::Falsificator) {
            prompt += "Test and refute the competing claim that equal total duration implies equal clock difference. State that counterhypothesis explicitly; use numeric_lhs=10*(1-sqrt(1-0.8^2)) and numeric_rhs=10*(1-sqrt(1-0.6^2)). These values are unequal.";
        } else {
            prompt += "Your concrete unequal-segment calculation is numeric_lhs=7-(4*sqrt(1-0.6^2)+3*sqrt(1-(-0.8)^2)) and numeric_rhs=2.";
        }
    }
    return prompt;
}

namespace {

size_t completeJsonObjectEnd(const std::string& text, size_t start) {
    if (start >= text.size() || text[start] != '{') return std::string::npos;
    int depth = 0;
    bool in_string = false;
    bool escaped = false;
    for (size_t index = start; index < text.size(); ++index) {
        const char ch = text[index];
        if (in_string) {
            if (escaped) escaped = false;
            else if (ch == '\\') escaped = true;
            else if (ch == '"') in_string = false;
            continue;
        }
        if (ch == '"') in_string = true;
        else if (ch == '{') ++depth;
        else if (ch == '}' && --depth == 0) return index;
    }
    return std::string::npos;
}

size_t skipWhitespace(const std::string& text, size_t start) {
    while (start < text.size() && (text[start] == ' ' || text[start] == '\t' || text[start] == '\r' || text[start] == '\n')) ++start;
    return start;
}

size_t completeJsonValueEnd(const std::string& text, size_t start) {
    if (start >= text.size()) return std::string::npos;
    if (text[start] == '"') {
        bool escaped = false;
        for (size_t index = start + 1; index < text.size(); ++index) {
            if (escaped) escaped = false;
            else if (text[index] == '\\') escaped = true;
            else if (text[index] == '"') return index;
        }
        return std::string::npos;
    }
    if (text[start] == '{') return completeJsonObjectEnd(text, start);
    if (text[start] == '[') {
        int depth = 0;
        bool in_string = false;
        bool escaped = false;
        for (size_t index = start; index < text.size(); ++index) {
            const char ch = text[index];
            if (in_string) {
                if (escaped) escaped = false;
                else if (ch == '\\') escaped = true;
                else if (ch == '"') in_string = false;
            } else if (ch == '"') in_string = true;
            else if (ch == '[') ++depth;
            else if (ch == ']' && --depth == 0) return index;
        }
        return std::string::npos;
    }
    size_t end = start;
    while (end < text.size() && text[end] != ',' && text[end] != '}') ++end;
    return end == start ? std::string::npos : end - 1;
}

std::string firstFieldValue(const std::string& object, const std::string& key) {
    const std::string token = "\"" + key + "\"";
    size_t position = object.find(token);
    if (position == std::string::npos) return {};
    position = skipWhitespace(object, position + token.size());
    if (position >= object.size() || object[position] != ':') return {};
    position = skipWhitespace(object, position + 1);
    const size_t end = completeJsonValueEnd(object, position);
    return end == std::string::npos ? std::string{} : object.substr(position, end - position + 1);
}

std::string canonicalCandidate(const std::string& object) {
    static const std::array<const char*, 8> fields = {
        "id", "statement", "domain", "assumptions", "verification_request", "numeric_lhs", "numeric_rhs", "lean_code"
    };
    std::ostringstream out;
    out << '{';
    bool first = true;
    for (const char* field : fields) {
        std::string value = firstFieldValue(object, field);
        // Empty Lean code is the explicit no-proof value in the protocol.
        // Supplying it during a structural repair does not add mathematical
        // content to an otherwise complete numeric candidate.
        // A source-research role often correctly has no executable numeric
        // encoding or Lean payload.  Preserve the one-object protocol by
        // materialising these explicit empty fields during a bounded repair;
        // without them an otherwise usable source hand-off was rejected only
        // because the local model omitted empty strings.
        if (value.empty() && (std::string(field) == "numeric_lhs" ||
                              std::string(field) == "numeric_rhs" ||
                              std::string(field) == "lean_code")) value = "\"\"";
        // A local model sometimes asks for both modes using the display text
        // "numeric|lean".  The object already contains numeric expressions;
        // choose the executable numeric path instead of discarding its
        // mathematical content. Lean remains available only through a later,
        // separate DEMONSTRATOR object with actual Lean source.
        if (std::string(field) == "verification_request" &&
            (value == "\"numeric|lean\"" || value == "\"lean|numeric\"")) value = "\"numeric\"";
        if (value.empty()) continue;
        if (!first) out << ',';
        out << '"' << field << "\":" << value;
        first = false;
    }
    out << '}';
    return out.str();
}

std::string repairEmbeddedNumericFields(std::string text) {
    // LFM occasionally serializes the two numeric fields into the request
    // value, for example: "verification_request":"numeric_lhs: ..., numeric_rhs: ...".
    // Extract only this explicitly labelled transport error; no formula is
    // invented or changed by the repair.
    // Do not use std::regex here.  A malformed, long model response can make
    // the backtracking implementation throw regex_error(error_stack), which
    // used to abort the entire research run before it could archive the role
    // response.  This bounded parser only recognizes the one transport error
    // we intentionally repair and otherwise leaves the response untouched.
    const std::string key = "\"verification_request\"";
    const size_t field_start = text.find(key);
    if (field_start == std::string::npos) return text;
    size_t value_start = skipWhitespace(text, field_start + key.size());
    if (value_start >= text.size() || text[value_start] != ':') return text;
    value_start = skipWhitespace(text, value_start + 1);
    if (value_start >= text.size() || text[value_start] != '"') return text;
    const size_t value_end = completeJsonValueEnd(text, value_start);
    if (value_end == std::string::npos) return text;
    const std::string value = text.substr(value_start + 1, value_end - value_start - 2);
    constexpr std::string_view lhs_marker = "numeric_lhs:";
    constexpr std::string_view rhs_marker = ", numeric_rhs:";
    const size_t lhs = value.find(lhs_marker);
    const size_t rhs = value.find(rhs_marker);
    if (lhs != 0 || rhs == std::string::npos) return text;
    const std::string left = value.substr(lhs_marker.size(), rhs - lhs_marker.size());
    const std::string right = value.substr(rhs + rhs_marker.size());
    if (left.empty() || right.empty()) return text;
    const std::string replacement = "\"verification_request\":\"numeric\",\"numeric_lhs\":\"" +
        left + "\",\"numeric_rhs\":\"" + right + "\"";
    text.replace(field_start, value_end - field_start + 1, replacement);
    return text;
}

std::string firstCandidateOnly(const std::string& text) {
    // LFM3 occasionally returns a correct first object followed by an
    // unsolicited second object.  The protocol permits one object; retaining
    // the complete first one is a lossless bounded repair, not a synthesis.
    const std::string objects_value = firstFieldValue(text, "objects");
    if (objects_value.empty() || objects_value.front() != '[') return {};
    const size_t candidate_start = skipWhitespace(objects_value, 1);
    const size_t candidate_end = completeJsonObjectEnd(objects_value, candidate_start);
    if (candidate_end == std::string::npos) return {};
    const std::string candidate = canonicalCandidate(objects_value.substr(candidate_start, candidate_end - candidate_start + 1));
    std::ostringstream out;
    out << '{';
    bool first = true;
    for (const char* field : {"role", "status", "summary", "research_kind", "parent_statement", "math_re_candidate_id"}) {
        const std::string value = firstFieldValue(text, field);
        if (value.empty() && (std::string(field) == "parent_statement" || std::string(field) == "math_re_candidate_id")) {
            if (!first) out << ',';
            out << '"' << field << "\":\"\"";
            first = false;
            continue;
        }
        if (value.empty()) return {};
        if (!first) out << ',';
        out << '"' << field << "\":" << value;
        first = false;
    }
    out << ",\"objects\":[" << candidate << "]}";
    return out.str();
}

std::string closeTruncatedJson(const std::string& text) {
    std::vector<char> stack;
    bool in_string = false;
    bool escaped = false;
    for (const char ch : text) {
        if (in_string) {
            if (escaped) escaped = false;
            else if (ch == '\\') escaped = true;
            else if (ch == '"') in_string = false;
            continue;
        }
        if (ch == '"') { in_string = true; continue; }
        if (ch == '{' || ch == '[') stack.push_back(ch);
        else if (ch == '}' || ch == ']') {
            if (stack.empty() || (ch == '}' && stack.back() != '{') || (ch == ']' && stack.back() != '[')) return text;
            stack.pop_back();
        }
    }
    if (in_string || stack.empty()) return text;
    std::string repaired = text;
    while (!stack.empty()) {
        repaired += stack.back() == '{' ? '}' : ']';
        stack.pop_back();
    }
    return repaired;
}

} // namespace

std::string normalizeResearchObject(const std::string& model_text, bool* repaired) {
    if (repaired) *repaired = false;
    const std::string numeric_repaired = repairEmbeddedNumericFields(model_text);
    const std::string delimiter_repaired = closeTruncatedJson(numeric_repaired);
    if (isStructuredResearchObject(delimiter_repaired)) {
        if (repaired && delimiter_repaired != model_text) *repaired = true;
        return delimiter_repaired;
    }

    const std::string first_candidate_only = firstCandidateOnly(numeric_repaired);
    if (!first_candidate_only.empty() && isStructuredResearchObject(first_candidate_only)) {
        if (repaired) *repaired = true;
        return first_candidate_only;
    }

    // A frequent LiteRT failure mode is an otherwise complete JSON object
    // followed by one or more stray closing delimiters.  Keep only the first
    // complete root object in that case; this removes transport noise but does
    // not manufacture or alter any mathematical content.
    const size_t root_start = skipWhitespace(numeric_repaired, 0);
    const size_t root_end = completeJsonObjectEnd(numeric_repaired, root_start);
    if (root_end != std::string::npos) {
        const std::string first_root = numeric_repaired.substr(root_start, root_end - root_start + 1);
        if (isStructuredResearchObject(first_root)) {
            if (repaired) *repaired = true;
            return first_root;
        }
    }

    // LFM3 can emit the role envelope and a candidate as two adjacent JSON
    // objects. Select exactly the first complete candidate; preserve the full
    // raw model response separately in the coordinator for auditability.
    const size_t envelope_start = skipWhitespace(numeric_repaired, 0);
    const size_t envelope_end = completeJsonObjectEnd(numeric_repaired, envelope_start);
    if (envelope_end == std::string::npos) return numeric_repaired;
    const std::string envelope = numeric_repaired.substr(envelope_start, envelope_end - envelope_start + 1);
    try {
        const auto value = software_json::parse(envelope);
        if (value.kind != software_json::Value::Kind::object_value || !value.object.count("role") ||
            !value.object.count("status") || !value.object.count("summary") || value.object.count("objects")) {
            return numeric_repaired;
        }
    } catch (...) {
        return numeric_repaired;
    }
    size_t candidate_start = skipWhitespace(model_text, envelope_end + 1);
    if (candidate_start >= numeric_repaired.size() || numeric_repaired[candidate_start] != ',') return numeric_repaired;
    candidate_start = skipWhitespace(numeric_repaired, candidate_start + 1);
    const size_t candidate_end = completeJsonObjectEnd(numeric_repaired, candidate_start);
    if (candidate_end == std::string::npos) return numeric_repaired;
    const std::string first_candidate = numeric_repaired.substr(candidate_start, candidate_end - candidate_start + 1);
    std::string candidate = envelope.substr(0, envelope.size() - 1) + ",\"objects\":[" + first_candidate + "]}";
    if (!isStructuredResearchObject(candidate)) {
        const std::string canonical = canonicalCandidate(first_candidate);
        candidate = envelope.substr(0, envelope.size() - 1) + ",\"objects\":[" + canonical + "]}";
    }
    if (!isStructuredResearchObject(candidate)) return numeric_repaired;
    if (repaired) *repaired = true;
    return candidate;
}

bool isStructuredResearchObject(const std::string& model_text) {
    try {
        const auto value = software_json::parse(model_text);
        if (value.kind != software_json::Value::Kind::object_value) return false;
        const auto stringField = [&](const char* name) {
            return value.object.count(name) && value.at(name).kind == software_json::Value::Kind::string_value;
        };
        if (!stringField("role") || !stringField("status") || !stringField("summary") ||
            !stringField("research_kind") || !stringField("parent_statement") || !stringField("math_re_candidate_id") || !value.object.count("objects") ||
            value.at("objects").kind != software_json::Value::Kind::array_value || value.at("objects").array.size() != 1) return false;
        const std::set<std::string> root_fields = {"role", "status", "summary", "research_kind", "parent_statement", "math_re_candidate_id", "objects"};
        for (const auto& [field, unused] : value.object) {
            (void)unused;
            if (!root_fields.count(field)) return false;
        }
        const auto& object = value.at("objects").array.front();
        if (object.kind != software_json::Value::Kind::object_value) return false;
        for (const char* field : {"id", "statement", "domain", "verification_request", "numeric_lhs", "numeric_rhs", "lean_code"}) {
            if (!object.object.count(field) || object.at(field).kind != software_json::Value::Kind::string_value) return false;
        }
        if (!object.object.count("assumptions") || object.at("assumptions").kind != software_json::Value::Kind::array_value) return false;
        const std::set<std::string> object_fields = {"id", "statement", "domain", "assumptions", "verification_request", "numeric_lhs", "numeric_rhs", "lean_code"};
        for (const auto& [field, unused] : object.object) {
            (void)unused;
            if (!object_fields.count(field)) return false;
        }
        const std::string request = object.at("verification_request").text;
        if (request != "numeric" && request != "lean" && request != "none") return false;
        const std::string role = value.at("role").text;
        // Lean is a deliberately single-owner handoff.  Treat an attempted
        // proof from an exploratory/review role as malformed protocol, not as
        // an ordinary verifier result that could poison the shared evidence.
        if (role != "DEMONSTRATOR" && (request == "lean" || !object.at("lean_code").text.empty())) return false;
        if (request == "numeric") {
            const std::string& lean = object.at("lean_code").text;
            // A numeric candidate may carry a genuine Lean theorem for a
            // second formal check, but Python or pseudocode must never enter
            // the Lean queue merely because it is non-empty.
            return !object.at("numeric_lhs").text.empty() && !object.at("numeric_rhs").text.empty() &&
                   (lean.empty() || hasLeanDeclaration(lean));
        }
        // A non-verifiable proposal may remain in the audit trail, but it
        // must not carry expressions or pseudo-Lean text that later tooling
        // could mistake for executable evidence.
        if (request == "none") return object.at("numeric_lhs").text.empty() && object.at("numeric_rhs").text.empty() &&
                              object.at("lean_code").text.empty();
        return !object.at("lean_code").text.empty();
    } catch (...) {
        return false;
    }
}

bool satisfiesTopicNumericContract(const std::string& model_text, const std::string& topic) {
    const bool proper_time = isProperTimeTopicText(topic);
    if (!proper_time) return true;
    try {
        const auto root = software_json::parse(model_text);
        const auto& objects = root.at("objects");
        if (objects.kind != software_json::Value::Kind::array_value || objects.array.size() != 1) return false;
        const auto& object = objects.array.front();
        if (object.at("verification_request").str() != "numeric") return false;
        const std::string encoding = object.at("numeric_lhs").str() + " " + object.at("numeric_rhs").str();
        // Each role must test a different concrete segment profile. Require
        // the actual Minkowski factor, while the numeric evaluator decides
        // the claimed equality rather than forcing every role to repeat one
        // hard-coded +0.6/-0.6 example.
        if (encoding.find("sqrt(") == std::string::npos || encoding.find("1-") == std::string::npos ||
            !(object.at("lean_code").str().empty() || hasLeanDeclaration(object.at("lean_code").str()))) return false;
        const std::string role = root.at("role").str();
        if (isProperTimeBoundTopicText(topic)) {
            const std::string& statement = object.at("statement").str();
            if (role == "EXPLORATOR") return encoding.find("5*sqrt") != std::string::npos && encoding.find("10*(1-sqrt") != std::string::npos;
            if (role == "ANALYTICUS") return encoding.find("2.5*sqrt") != std::string::npos && encoding.find("+5+") != std::string::npos;
            if (role == "FALSIFICATOR") return encoding.find("2.5*sqrt") != std::string::npos && encoding.find("10*(1-sqrt") != std::string::npos &&
                (containsCaseInsensitive(statement, "same-t") || containsCaseInsensitive(statement, "same T") || containsCaseInsensitive(statement, "same total"));
            if (role == "DEMONSTRATOR") return encoding.find("5*sqrt") != std::string::npos && encoding.find("0.8") != std::string::npos;
            return false;
        }
        if (requiresProfileComparison(topic) && role == "FALSIFICATOR") {
            const std::string& statement = object.at("statement").str();
            return encoding.find("0.8") != std::string::npos && encoding.find("0.6") != std::string::npos &&
                (containsCaseInsensitive(statement, "equal total") || containsCaseInsensitive(statement, "same total") ||
                 containsCaseInsensitive(statement, "gleicher gesamtdauer"));
        }
        if (role == "EXPLORATOR") return encoding.find("-0.6") != std::string::npos && encoding.find("5*sqrt") != std::string::npos;
        if (role == "ANALYTICUS") return encoding.find("2*(1-sqrt") != std::string::npos && encoding.find("3*(1-sqrt") != std::string::npos;
        if (role == "FALSIFICATOR") {
            const std::string& statement = object.at("statement").str();
            const bool names_competing_claim = containsCaseInsensitive(statement, "equal total") ||
                containsCaseInsensitive(statement, "same total") || containsCaseInsensitive(statement, "Gesamtdauer");
            return encoding.find("0.8") != std::string::npos && encoding.find("0.6") != std::string::npos && names_competing_claim;
        }
        if (role == "DEMONSTRATOR") return encoding.find("4*sqrt") != std::string::npos && encoding.find("3*sqrt") != std::string::npos &&
                                         encoding.find("0.8") != std::string::npos;
        return false;
    } catch (...) { return false; }
}

} // namespace mre::axioma
