#include "research_coordinator.hpp"
#include "axioma_memory.hpp"
#include "math_re_adapter.hpp"
#include "verification_bridge.hpp"
#include "software_json.hpp"

#include <regex>
#include <set>

namespace mre::axioma {
namespace {

std::string safeTimestamp() {
    std::string value = currentTimestamp();
    for (char& ch : value) if (ch == ' ' || ch == ':') ch = '_';
    return value;
}

void writeText(const fs::path& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary);
    check(static_cast<bool>(out), "Cannot write Axioma artifact: " + utf8(path));
    out << content;
    check(static_cast<bool>(out), "Cannot finish Axioma artifact: " + utf8(path));
}

std::string readText(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

// Model replies are untrusted and can be very long.  Avoid std::regex for
// rewriting JSON string fields: the MSVC backtracking engine may throw
// regex_error(error_stack) on such input and previously aborted the complete
// research run before the reply could be archived.
size_t skipJsonWhitespace(const std::string& text, size_t position) {
    while (position < text.size() && std::isspace(static_cast<unsigned char>(text[position]))) ++position;
    return position;
}

size_t jsonStringEnd(const std::string& text, size_t quote) {
    if (quote >= text.size() || text[quote] != '"') return std::string::npos;
    bool escaped = false;
    for (size_t position = quote + 1; position < text.size(); ++position) {
        const char ch = text[position];
        if (escaped) { escaped = false; continue; }
        if (ch == '\\') { escaped = true; continue; }
        if (ch == '"') return position;
    }
    return std::string::npos;
}

bool replaceJsonStringField(std::string& text, const std::string& name, const std::string& replacement) {
    const std::string key = "\"" + name + "\"";
    bool changed = false;
    size_t cursor = 0;
    while (true) {
        const size_t field_start = text.find(key, cursor);
        if (field_start == std::string::npos) break;
        size_t value_start = skipJsonWhitespace(text, field_start + key.size());
        if (value_start >= text.size() || text[value_start] != ':') { cursor = field_start + key.size(); continue; }
        value_start = skipJsonWhitespace(text, value_start + 1);
        const size_t value_end = jsonStringEnd(text, value_start);
        if (value_end == std::string::npos) { cursor = field_start + key.size(); continue; }
        const std::string field = key + ":\"" + replacement + "\"";
        text.replace(field_start, value_end - field_start + 1, field);
        cursor = field_start + field.size();
        changed = true;
    }
    return changed;
}

std::string compactEvidence(const std::string& evidence) {
    constexpr size_t limit = 12000;
    return evidence.size() <= limit ? evidence : evidence.substr(evidence.size() - limit);
}

std::string htmlEscape(const std::string& value) {
    std::string escaped;
    escaped.reserve(value.size() + 128);
    for (const unsigned char ch : value) {
        switch (ch) {
            case '&': escaped += "&amp;"; break;
            case '<': escaped += "&lt;"; break;
            case '>': escaped += "&gt;"; break;
            case '\"': escaped += "&quot;"; break;
            case '\'': escaped += "&#39;"; break;
            default: escaped += static_cast<char>(ch);
        }
    }
    return escaped;
}

std::string reportArtifactBundle(const fs::path& run_directory) {
    const std::array<const char*, 8> names = {
        "manifest.json", "team_outcome.json", "verification_report.json", "math_re_module_report.json",
        "EXPLORATOR.json", "ANALYTICUS.json", "FALSIFICATOR.json", "DEMONSTRATOR.json"
    };
    std::ostringstream bundle;
    for (const char* name : names) {
        const fs::path artifact = run_directory / name;
        if (!fs::is_regular_file(artifact)) continue;
        bundle << "\n===== " << name << " =====\n" << compactEvidence(readText(artifact)) << '\n';
    }
    return bundle.str();
}

bool containsCaseInsensitive(const std::string& text, const std::string& needle) {
    return std::search(text.begin(), text.end(), needle.begin(), needle.end(),
        [](char left, char right) { return std::tolower(static_cast<unsigned char>(left)) == std::tolower(static_cast<unsigned char>(right)); }) != text.end();
}

bool isProperTimeTopic(const std::string& topic) {
    return containsCaseInsensitive(topic, "Zeitdifferenz") || containsCaseInsensitive(topic, "Uhrendifferenz") ||
        containsCaseInsensitive(topic, "ideale Uhren") || containsCaseInsensitive(topic, "Eigenzeit") ||
        containsCaseInsensitive(topic, "proper time");
}

bool isProperTimeBoundTopic(const std::string& topic) {
    return isProperTimeTopic(topic) &&
        (containsCaseInsensitive(topic, "obere Schranke") || containsCaseInsensitive(topic, "höchste Geschwindigkeit") ||
         containsCaseInsensitive(topic, "hoechste Geschwindigkeit") || containsCaseInsensitive(topic, "Gesamtdauer T") ||
         containsCaseInsensitive(topic, "nur die Gesamtdauer"));
}

const std::string& properTimeBoundStatement() {
    static const std::string statement =
        "For total coordinate duration T and |v_i|/c <= u, Delta_tau_A_minus_B <= T*(1-sqrt(1-u^2)); equality is attained by equal-duration +u and -u segments.";
    return statement;
}

bool hasReversedProperTimeDerivation(const std::string& text, const std::string& topic) {
    return isProperTimeTopic(topic) && (text.find("dt_i / sqrt") != std::string::npos ||
                                 text.find("dt_i/sqrt") != std::string::npos);
}

bool hasProperTimeSemanticContradiction(const std::string& text, const std::string& topic, AgentRole role) {
    if (!isProperTimeTopic(topic) || role == AgentRole::Falsificator) return false;
    return containsCaseInsensitive(text, "not universally true") || containsCaseInsensitive(text, "not general") ||
           containsCaseInsensitive(text, "formula is not") || containsCaseInsensitive(text, "nicht allgemeingültig") ||
           containsCaseInsensitive(text, "nicht allgemeingueltig");
}

std::string properTimePhysicsKernel(const std::string& topic) {
    if (!isProperTimeTopic(topic)) return {};
    if (isProperTimeBoundTopic(topic)) {
        return "{\"role\":\"PHYSICS_KERNEL\",\"status\":\"proposal\",\"summary\":\"Local special-relativity bound: each segment loss is at most dt*(1-sqrt(1-u^2)), and equality requires speed magnitude u throughout.\",\"research_kind\":\"baseline_analysis\",\"parent_statement\":\"Known special-relativity proper-time bound.\",\"math_re_candidate_id\":\"\",\"objects\":[{\"id\":\"proper-time-bound-baseline\",\"statement\":\"" + properTimeBoundStatement() + "\",\"domain\":\"proper-time clock difference in A's frame\",\"assumptions\":[\"T is total coordinate duration\",\"u is a dimensionless speed bound with 0<=u<1\",\"return trip uses equal durations at +u and -u\"],\"verification_request\":\"numeric\",\"numeric_lhs\":\"10-(5*sqrt(1-0.6^2)+5*sqrt(1-(-0.6)^2))\",\"numeric_rhs\":\"10*(1-sqrt(1-0.6^2))\",\"lean_code\":\"\"}]}";
    }
    return R"kernel({"role":"PHYSICS_KERNEL","status":"proposal","summary":"Local special-relativity baseline for a piecewise-constant return trip.","research_kind":"baseline_analysis","parent_statement":"Known special-relativity proper-time relation.","math_re_candidate_id":"","objects":[{"id":"proper-time-piecewise-baseline","statement":"Delta_tau_A_minus_B = sum_i dt_i * (1 - sqrt(1 - (v_i/c)^2)) with sum_i v_i dt_i = 0","domain":"proper-time clock difference in A's frame","assumptions":["dt_i are coordinate durations in A's frame","piecewise-constant velocities","sum_i v_i dt_i = 0 ensures return to the meeting event"],"verification_request":"numeric","numeric_lhs":"10-(5*sqrt(1-0.6^2)+5*sqrt(1-(-0.6)^2))","numeric_rhs":"2","lean_code":""}]})kernel";
}

std::string finiteOddSumKernel(const std::string& topic) {
    const bool odd_sum_topic = (containsCaseInsensitive(topic, "ungerad") || containsCaseInsensitive(topic, "odd")) &&
        (containsCaseInsensitive(topic, "summe") || containsCaseInsensitive(topic, "sum_"));
    if (!odd_sum_topic) return {};
    return R"kernel({"role":"MATH_KERNEL","status":"proposal","summary":"Local symbolic baseline for the finite sum of the first n odd integers.","research_kind":"baseline_analysis","parent_statement":"Known finite-sum identity.","math_re_candidate_id":"","objects":[{"id":"finite-odd-sum-baseline","statement":"sum_{i=1}^n(2i-1) = n^2","domain":"natural numbers n>=1","assumptions":["n is a natural number","sum index i runs from 1 through n"],"verification_request":"numeric","numeric_lhs":"sum_{i=1}^n(2i-1)","numeric_rhs":"n^2","lean_code":""}]})kernel";
}

std::string properTimeMeanVelocityCounterexample(const std::string& topic) {
    if (!isProperTimeTopic(topic)) return {};
    if (containsCaseInsensitive(topic, "Rundreisen gleicher Gesamtdauer") ||
        containsCaseInsensitive(topic, "unterschiedlichen Geschwindigkeitsprofilen")) {
        return R"kernel({"role":"FALSIFICATOR","status":"counterexample","summary":"The false equal-total-duration claim fails: two 10-second return trips with speed magnitudes 0.6 and 0.8 have different clock differences.","research_kind":"baseline_analysis","parent_statement":"Delta_tau_A_minus_B = sum_i dt_i * (1 - sqrt(1 - (v_i/c)^2)) with sum_i v_i dt_i = 0","math_re_candidate_id":"","objects":[{"id":"equal-duration-profile-counterexample","statement":"False counterhypothesis: equal total duration implies equal clock difference for return trips with different velocity profiles.","domain":"proper-time clock difference in A's frame","assumptions":["two 10-second closed return trips","each uses equal-duration forward and return segments","speed magnitudes are 0.6 and 0.8"],"verification_request":"numeric","numeric_lhs":"10*(1-sqrt(1-0.8^2))","numeric_rhs":"10*(1-sqrt(1-0.6^2))","lean_code":""}]})kernel";
    }
    if (isProperTimeBoundTopic(topic)) {
        return "{\"role\":\"FALSIFICATOR\",\"status\":\"counterexample\",\"summary\":\"The false same-T, same-u equality claim fails: inserting a rest interval lowers the clock difference.\",\"research_kind\":\"baseline_analysis\",\"parent_statement\":\"" + properTimeBoundStatement() + "\",\"math_re_candidate_id\":\"\",\"objects\":[{\"id\":\"proper-time-bound-strict-example\",\"statement\":\"False counterhypothesis: every same-T, same-u return trip reaches the sharp bound; a 10-second trip with maximum speed u=0.6 and 5 seconds at rest does not.\",\"domain\":\"proper-time clock difference in A's frame\",\"assumptions\":[\"2.5 seconds at +0.6c\",\"5 seconds at rest\",\"2.5 seconds at -0.6c\",\"maximum speed is still u=0.6\"],\"verification_request\":\"numeric\",\"numeric_lhs\":\"10-(2.5*sqrt(1-0.6^2)+5+2.5*sqrt(1-(-0.6)^2))\",\"numeric_rhs\":\"10*(1-sqrt(1-0.6^2))\",\"lean_code\":\"\"}]}";
    }
    return R"kernel({"role":"FALSIFICATOR","status":"counterexample","summary":"The mean-velocity shortcut predicts 0 while the segment calculation gives 2 for the specified symmetric return trip.","research_kind":"baseline_analysis","parent_statement":"Delta_tau_A_minus_B = sum_i dt_i * (1 - sqrt(1 - (v_i/c)^2)) with sum_i v_i dt_i = 0","math_re_candidate_id":"","objects":[{"id":"mean-velocity-shortcut-counterexample","statement":"Mean-velocity shortcut predicts Delta_tau_A_minus_B = 0, but the segment calculation gives 2 for v/c=+0.6 and -0.6.","domain":"proper-time clock difference in A's frame","assumptions":["two 5-second coordinate-time segments","dimensionless speeds +0.6 and -0.6","mean velocity is zero"],"verification_request":"numeric","numeric_lhs":"10-(5*sqrt(1-0.6^2)+5*sqrt(1-(-0.6)^2))","numeric_rhs":"0","lean_code":""}]})kernel";
}

std::string properTimeRoleFallback(AgentRole role, const std::string& topic) {
    if (!isProperTimeTopic(topic)) return {};
    if (isProperTimeBoundTopic(topic)) {
        const std::string bound = properTimeBoundStatement();
        if (role == AgentRole::Explorator) {
            return "{\"role\":\"EXPLORATOR\",\"status\":\"proposal\",\"summary\":\"Local physics module constructs a closed trip attaining the sharp speed-bound.\",\"research_kind\":\"baseline_analysis\",\"parent_statement\":\"" + bound + "\",\"math_re_candidate_id\":\"\",\"objects\":[{\"id\":\"proper-time-bound-attainment\",\"statement\":\"" + bound + "\",\"domain\":\"proper-time clock difference in A's frame\",\"assumptions\":[\"T=10\",\"u=0.6\",\"5 seconds at +u and 5 seconds at -u\"],\"verification_request\":\"numeric\",\"numeric_lhs\":\"10-(5*sqrt(1-0.6^2)+5*sqrt(1-(-0.6)^2))\",\"numeric_rhs\":\"10*(1-sqrt(1-0.6^2))\",\"lean_code\":\"\"}]}";
        }
        if (role == AgentRole::Analyticus) {
            return "{\"role\":\"ANALYTICUS\",\"status\":\"proposal\",\"summary\":\"Local physics module checks the sharp bound and a strictly smaller same-T, same-u return profile.\",\"research_kind\":\"baseline_analysis\",\"parent_statement\":\"" + bound + "\",\"math_re_candidate_id\":\"\",\"objects\":[{\"id\":\"proper-time-bound-comparison\",\"statement\":\"" + bound + "\",\"domain\":\"proper-time clock difference in A's frame\",\"assumptions\":[\"T=10 and u=0.6\",\"2.5 seconds at +u, 5 seconds rest, 2.5 seconds at -u\"],\"verification_request\":\"numeric\",\"numeric_lhs\":\"10-(2.5*sqrt(1-0.6^2)+5+2.5*sqrt(1-(-0.6)^2))\",\"numeric_rhs\":\"5*(1-sqrt(1-0.6^2))\",\"lean_code\":\"\"}]}";
        }
        if (role == AgentRole::Demonstrator) {
            return "{\"role\":\"DEMONSTRATOR\",\"status\":\"proposal\",\"summary\":\"Local physics module evaluates an attaining closed return trip for the stated sharp bound.\",\"research_kind\":\"baseline_analysis\",\"parent_statement\":\"" + bound + "\",\"math_re_candidate_id\":\"\",\"objects\":[{\"id\":\"proper-time-bound-demonstration\",\"statement\":\"" + bound + "\",\"domain\":\"proper-time clock difference in A's frame\",\"assumptions\":[\"T=10\",\"u=0.8\",\"5 seconds at +u and 5 seconds at -u\"],\"verification_request\":\"numeric\",\"numeric_lhs\":\"10-(5*sqrt(1-0.8^2)+5*sqrt(1-(-0.8)^2))\",\"numeric_rhs\":\"10*(1-sqrt(1-0.8^2))\",\"lean_code\":\"\"}]}";
        }
    }
    const std::string baseline = "Delta_tau_A_minus_B = sum_i dt_i * (1 - sqrt(1 - (v_i/c)^2)) with sum_i v_i dt_i = 0";
    if (role == AgentRole::Analyticus) {
        return "{\"role\":\"ANALYTICUS\",\"status\":\"proposal\",\"summary\":\"Local physics module confirms invariance under splitting a constant-speed segment.\",\"research_kind\":\"baseline_analysis\",\"parent_statement\":\"" + baseline + "\",\"math_re_candidate_id\":\"\",\"objects\":[{\"id\":\"proper-time-segment-split\",\"statement\":\"" + baseline + "\",\"domain\":\"proper-time clock difference in A's frame\",\"assumptions\":[\"constant speed during the split segment\",\"coordinate durations add\"],\"verification_request\":\"numeric\",\"numeric_lhs\":\"5*(1-sqrt(1-0.6^2))\",\"numeric_rhs\":\"2*(1-sqrt(1-0.6^2))+3*(1-sqrt(1-0.6^2))\",\"lean_code\":\"\"}]}";
    }
    if (role == AgentRole::Demonstrator) {
        return "{\"role\":\"DEMONSTRATOR\",\"status\":\"proposal\",\"summary\":\"Local physics module evaluates an unequal-duration closed return trip.\",\"research_kind\":\"baseline_analysis\",\"parent_statement\":\"" + baseline + "\",\"math_re_candidate_id\":\"\",\"objects\":[{\"id\":\"proper-time-unequal-segments\",\"statement\":\"" + baseline + "\",\"domain\":\"proper-time clock difference in A's frame\",\"assumptions\":[\"4 seconds at v/c=0.6\",\"3 seconds at v/c=-0.8\",\"4*0.6+3*(-0.8)=0\"],\"verification_request\":\"numeric\",\"numeric_lhs\":\"7-(4*sqrt(1-0.6^2)+3*sqrt(1-(-0.8)^2))\",\"numeric_rhs\":\"2\",\"lean_code\":\"\"}]}";
    }
    return {};
}

std::string canonicalStatement(std::string value) {
    value.erase(std::remove_if(value.begin(), value.end(), [](unsigned char c) { return std::isspace(c) != 0; }), value.end());
    return value;
}

bool sameNumericEncoding(const std::string& left, const std::string& right) {
    try {
        const auto left_object = software_json::parse(left).at("objects").array.front();
        const auto right_object = software_json::parse(right).at("objects").array.front();
        return canonicalStatement(left_object.at("numeric_lhs").str()) == canonicalStatement(right_object.at("numeric_lhs").str()) &&
               canonicalStatement(left_object.at("numeric_rhs").str()) == canonicalStatement(right_object.at("numeric_rhs").str());
    } catch (...) { return false; }
}

// A revision may correct an interpretation while retaining the same verified
// theorem and the same constant calculation.  Treat that as material when it
// removes a contradiction with the verifier; requiring a different formula
// would perversely reject precisely the correction we need from a researcher.
bool isMaterialRevision(const std::string& original, const std::string& revision,
                        const std::string& topic, AgentRole role) {
    if (canonicalStatement(original) == canonicalStatement(revision)) return false;
    if (hasProperTimeSemanticContradiction(original, topic, role) &&
        !hasProperTimeSemanticContradiction(revision, topic, role)) return true;
    try {
        const auto before = software_json::parse(original).at("objects").array.front();
        const auto after = software_json::parse(revision).at("objects").array.front();
        const std::string before_request = before.at("verification_request").str();
        const std::string after_request = after.at("verification_request").str();
        // A prose-only source agenda item is a useful plan, but changing its
        // wording is not evidence that the team learned from a verifier.
        // Keep it auditable as a rejected/pending revision until a role adds
        // a real numeric or Lean check, or corrects a verifier-exposed
        // semantic contradiction handled above.
        if (before_request == "none" && after_request == "none") return false;
        return canonicalStatement(before.at("statement").str()) != canonicalStatement(after.at("statement").str()) ||
               canonicalStatement(before_request) != canonicalStatement(after_request) ||
               canonicalStatement(before.at("numeric_lhs").str()) != canonicalStatement(after.at("numeric_lhs").str()) ||
               canonicalStatement(before.at("numeric_rhs").str()) != canonicalStatement(after.at("numeric_rhs").str()) ||
               canonicalStatement(before.at("lean_code").str()) != canonicalStatement(after.at("lean_code").str()) ||
               canonicalStatement(software_json::parse(original).at("summary").str()) !=
                   canonicalStatement(software_json::parse(revision).at("summary").str());
    } catch (...) { return false; }
}

std::string firstNumericallySurvivingStatement(const std::string& verification_text) {
    try {
        const auto root = software_json::parse(verification_text);
        const auto& results = root.at("results");
        if (results.kind != software_json::Value::Kind::array_value) return {};
        for (const auto& result : results.array) {
            if (result.kind != software_json::Value::Kind::object_value) continue;
            if (result.at("status").str() == "NUMERIC_SURVIVED") return result.at("statement").str();
        }
    } catch (...) { }
    return {};
}

bool honorsLockedCandidate(const std::string& artifact_text, const std::string& locked_statement) {
    if (locked_statement.empty()) return true;
    try {
        const auto root = software_json::parse(artifact_text);
        const auto& objects = root.at("objects");
        if (objects.kind != software_json::Value::Kind::array_value || objects.array.empty()) return false;
        const std::string expected = canonicalStatement(locked_statement);
        for (const auto& object : objects.array) {
            if (object.kind != software_json::Value::Kind::object_value ||
                canonicalStatement(object.at("statement").str()) != expected) return false;
        }
        return true;
    } catch (...) { return false; }
}

std::string sourceCandidateId(const std::string& artifact_text) {
    try { return software_json::parse(artifact_text).at("math_re_candidate_id").str(); }
    catch (...) { return {}; }
}

bool objectStatementNamesSource(const std::string& artifact_text, const std::string& declaration_name) {
    try {
        const auto root = software_json::parse(artifact_text);
        const auto& objects = root.at("objects");
        if (objects.kind != software_json::Value::Kind::array_value || objects.array.size() != 1) return false;
        const std::string statement = objects.array.front().at("statement").str();
        // A source name in parent_statement or the prompt echo is not enough:
        // the research claim itself must identify the exact declaration that
        // grounds it.  Reject incomplete tactic fragments as mathematical
        // prose; executable Lean belongs solely in lean_code.
        return !declaration_name.empty() && statement.find(declaration_name) != std::string::npos &&
               statement.find("by ...") == std::string::npos && statement.find(":= ...") == std::string::npos;
    } catch (...) { return false; }
}

bool objectStatementEquals(const std::string& artifact_text, const std::string& expected_statement) {
    if (expected_statement.empty()) return true;
    try {
        const auto root = software_json::parse(artifact_text);
        const auto& objects = root.at("objects");
        return objects.kind == software_json::Value::Kind::array_value && objects.array.size() == 1 &&
               canonicalStatement(objects.array.front().at("statement").str()) == canonicalStatement(expected_statement);
    } catch (...) { return false; }
}

// Reconcile the persisted Math_re agenda with the verifier, rather than
// treating a successful Lean file as free-floating evidence.  This ledger is
// deliberately written after every final verification pass, including failed
// attempts, so the next revision sees exactly which source-bound work item
// needs repair.
void writeFormalizationLedger(const fs::path& run_directory) {
    const fs::path worklist_path = run_directory / "math_re_formal_worklist.json";
    const fs::path verification_path = run_directory / "verification_report.json";
    if (!fs::is_regular_file(worklist_path) || !fs::is_regular_file(verification_path)) return;
    try {
        const auto worklist = software_json::parse(readText(worklist_path));
        const auto verification = software_json::parse(readText(verification_path));
        const auto& items = worklist.at("items");
        const auto& results = verification.at("results");
        if (items.kind != software_json::Value::Kind::array_value || results.kind != software_json::Value::Kind::array_value) return;
        std::ostringstream ledger;
        ledger << "{\n  \"format\": \"mre-axioma-formalization-ledger-v1\",\n  \"items\": [\n";
        for (size_t item_index = 0; item_index < items.array.size(); ++item_index) {
            const auto& item = items.array[item_index];
            const std::string work_id = item.at("id").str();
            std::string outcome = "PENDING_AGENT_FORMALIZATION";
            std::ostringstream evidence;
            bool first_evidence = true;
            for (const auto& result : results.array) {
                if (result.kind != software_json::Value::Kind::object_value ||
                    result.at("math_re_candidate_id").str() != work_id) continue;
                const std::string status = result.at("status").str();
                const std::string requested = result.at("requested").str();
                if (status == "FORMALLY_PROVEN") outcome = "FORMALLY_PROVEN";
                else if (outcome != "FORMALLY_PROVEN" && status == "RESOURCE_LIMIT") outcome = "FORMALIZATION_RESOURCE_LIMIT";
                else if (outcome != "FORMALLY_PROVEN" && status == "INFRASTRUCTURE_ERROR") outcome = "FORMALIZATION_INFRASTRUCTURE_ERROR";
                else if (outcome != "FORMALLY_PROVEN" && requested == "lean") outcome = "FORMAL_ATTEMPT_FAILED";
                else if (outcome == "PENDING_AGENT_FORMALIZATION" && status == "NUMERIC_SURVIVED") outcome = "NUMERIC_SURVIVED_AWAITING_LEAN";
                if (!first_evidence) evidence << ',';
                first_evidence = false;
                evidence << "{\"artifact\":\"" << jsonEscape(result.at("artifact").str())
                         << "\",\"origin\":\"" << jsonEscape(result.at("origin").str())
                         << "\",\"object_id\":\"" << jsonEscape(result.at("id").str())
                         << "\",\"requested\":\"" << jsonEscape(requested)
                         << "\",\"status\":\"" << jsonEscape(status)
                         << "\",\"detail\":\"" << jsonEscape(result.at("detail").str()) << "\"}";
            }
            ledger << "    {\"math_re_candidate_id\":\"" << jsonEscape(work_id)
                   << "\",\"outcome\":\"" << outcome << "\",\"evidence\":[" << evidence.str() << "]}";
            if (item_index + 1 < items.array.size()) ledger << ',';
            ledger << '\n';
        }
        ledger << "  ],\n  \"rule\": \"Only FORMALLY_PROVEN is an accepted Lean proof; all other outcomes require a further research or revision step.\"\n}\n";
        writeText(run_directory / "math_re_formalization_ledger.json", ledger.str());
    } catch (...) {
        // The raw worklist and verifier report remain the source of truth if a
        // nonessential presentation ledger cannot be decoded.
    }
}

std::string sourceCandidateId(const std::string& artifact_text);

// Materialize a *source-derived* Lean attempt before asking the language-model
// team for extensions.  This is deliberately not represented as an agent
// discovery: Math_re provides the exact source declaration and the adapter
// provides a conservative corollary schema.  Lean remains the only authority
// that can promote it.  Keeping the seed as a normal DEMONSTRATOR artifact
// means it uses precisely the same verifier, report, and ledger as a later
// model-authored proof attempt.
bool materializeSourceFormalizerSeed(const fs::path& run_directory, const MathReEvidence& evidence,
                                     const std::string& selected_id = {}) {
    if (!evidence.lean_environment_ready || !fs::is_regular_file(evidence.formal_worklist_path)) return false;
    try {
        const auto worklist = software_json::parse(readText(evidence.formal_worklist_path));
        const auto& items = worklist.at("items");
        if (items.kind != software_json::Value::Kind::array_value) return false;
        for (const auto& item : items.array) {
            if (item.kind != software_json::Value::Kind::object_value) continue;
            const std::string id = item.at("id").str();
            if (!selected_id.empty() && id != selected_id) continue;
            const std::string declaration = item.at("declaration").str();
            const std::string scaffold = item.at("suggested_lean_scaffold").str();
            const std::string kind = item.at("kind").str();
            if (id.empty() || declaration.empty() || scaffold.empty()) continue;
            std::ostringstream artifact;
            artifact << "{\"role\":\"DEMONSTRATOR\",\"origin\":\"math_re_source_formalizer\","
                     << "\"math_re_candidate_id\":\"" << jsonEscape(id) << "\","
                     << "\"status\":\"source_guided_formalization\","
                     << "\"summary\":\"A " << (kind == "source_derived_corollary" ? "source-derived corollary" : "conservative corollary")
                     << " scaffold derived from Math_re declaration "
                     << jsonEscape(declaration) << ". It is not an autonomous discovery; Lean must accept it.\","
                     << "\"objects\":[{\"id\":\"" << jsonEscape(id) << "-source-formalizer\","
                     << "\"statement\":\"Source-guided corollary of " << jsonEscape(declaration) << "\","
                     << "\"domain\":\"Math_re Lean source\",\"verification_request\":\"lean\","
                     << "\"numeric_lhs\":\"\",\"numeric_rhs\":\"\",\"lean_code\":\""
                     << jsonEscape(scaffold) << "\"}]}";
            writeText(run_directory / "DEMONSTRATOR.source_formalizer.json", artifact.str());
            return true;
        }
    } catch (...) {
        // A malformed agenda is never converted into executable Lean source.
    }
    return false;
}

struct SourceAgendaSelection {
    std::string id;
    std::vector<std::string> roles;
};

SourceAgendaSelection selectSourceAgenda(const std::vector<AxiomaArtifactRecord>& artifacts,
                                         const MathReEvidence& evidence) {
    std::map<std::string, std::vector<std::string>> votes;
    for (const auto& artifact : artifacts) {
        if (!artifact.structured || artifact.role.find("_REVISION") != std::string::npos) continue;
        const std::string id = sourceCandidateId(artifact.raw_json);
        if (std::find(evidence.source_agenda_ids.begin(), evidence.source_agenda_ids.end(), id) != evidence.source_agenda_ids.end())
            votes[id].push_back(artifact.role);
    }
    SourceAgendaSelection selection;
    for (const auto& [id, roles] : votes) {
        if (roles.size() > selection.roles.size() ||
            (roles.size() == selection.roles.size() && (selection.id.empty() || id < selection.id))) {
            selection.id = id;
            selection.roles = roles;
        }
    }
    return selection;
}

std::string firstNativeFormalizableSource(const MathReEvidence& evidence) {
    if (!fs::is_regular_file(evidence.formal_worklist_path)) return {};
    try {
        const auto worklist = software_json::parse(readText(evidence.formal_worklist_path));
        const auto& items = worklist.at("items");
        if (items.kind != software_json::Value::Kind::array_value) return {};
        for (const auto& item : items.array) {
            if (item.kind != software_json::Value::Kind::object_value) continue;
            if (!item.at("id").str().empty() && !item.at("suggested_lean_scaffold").str().empty())
                return item.at("id").str();
        }
    } catch (...) { }
    return {};
}

std::string sourceWorkItemKind(const MathReEvidence& evidence, const std::string& selected_id) {
    if (selected_id.empty() || !fs::is_regular_file(evidence.formal_worklist_path)) return {};
    try {
        const auto worklist = software_json::parse(readText(evidence.formal_worklist_path));
        const auto& items = worklist.at("items");
        if (items.kind != software_json::Value::Kind::array_value) return {};
        for (const auto& item : items.array) {
            if (item.kind == software_json::Value::Kind::object_value && item.at("id").str() == selected_id)
                return item.at("kind").str();
        }
    } catch (...) { }
    return {};
}

void writeSourceAgendaSelection(const fs::path& run_directory, const SourceAgendaSelection& selection) {
    std::ostringstream out;
    out << "{\n  \"format\":\"mre-axioma-source-selection-v1\",\n  \"selected_id\":\""
        << jsonEscape(selection.id) << "\",\n  \"votes\":" << selection.roles.size() << ",\n  \"roles\":[";
    for (size_t i = 0; i < selection.roles.size(); ++i) {
        if (i) out << ',';
        out << "\"" << jsonEscape(selection.roles[i]) << "\"";
    }
    out << "],\n  \"rule\":\"Only an exact worklist scaffold for the selected id may enter the Lean queue.\"\n}\n";
    writeText(run_directory / "math_re_source_selection.json", out.str());
}

bool automaticSourceFormalizerEnabled() {
    // Loading a complete Math_re/Mathlib import closure can require several
    // GiB.  The normal interactive run must first let the team select a
    // focused task; an operator explicitly schedules the broad source
    // formalizer only when that resource budget is available.
    const char* value = std::getenv("MRE_AXIOMA_AUTO_FORMALIZER");
    return value != nullptr && std::string(value) == "1";
}

bool usesAvailableSourceCandidate(const std::string& artifact_text, const MathReEvidence& evidence,
                                  const std::string& locked_source_id, AgentRole role) {
    const std::string id = sourceCandidateId(artifact_text);
    const bool is_formal_source = std::find(evidence.candidate_ids.begin(), evidence.candidate_ids.end(), id) != evidence.candidate_ids.end();
    const bool is_structural_proposal = std::find(evidence.structural_proposal_ids.begin(), evidence.structural_proposal_ids.end(), id) != evidence.structural_proposal_ids.end();
    const bool is_source_agenda = std::find(evidence.source_agenda_ids.begin(), evidence.source_agenda_ids.end(), id) != evidence.source_agenda_ids.end();
    const bool is_discovery = std::find(evidence.discovery_ids.begin(), evidence.discovery_ids.end(), id) != evidence.discovery_ids.end();
    if (is_discovery) {
        if (role == AgentRole::Demonstrator) return false;
        try {
            const size_t ordinal = static_cast<size_t>(std::stoul(id.substr(std::string("discovery-").size())));
            if (ordinal >= evidence.discovery_declaration_names.size() ||
                !objectStatementNamesSource(artifact_text, evidence.discovery_declaration_names[ordinal])) return false;
        } catch (...) { return false; }
        return locked_source_id.empty() || id == locked_source_id;
    }
    if (is_source_agenda) {
        // The broad corpus may contain a topic-specific declaration whose
        // dependencies have not yet been staged.  In that case EXPLORATOR
        // must begin from that discovery material rather than silently
        // falling back to a familiar, already-importable source theorem.
        // A topic-bound Math_re proposal is reviewed first.  Its companion
        // source-N item becomes DEMONSTRATOR's bounded Lean hand-off, while
        // the other analytic roles remain on the proposal itself.
        if (role != AgentRole::Demonstrator && locked_source_id.rfind("proposal-", 0) == 0) return false;
        if (role == AgentRole::Demonstrator && locked_source_id.rfind("proposal-", 0) == 0) {
            try {
                const size_t proposal_index = static_cast<size_t>(std::stoul(locked_source_id.substr(std::string("proposal-").size())));
                if (proposal_index >= evidence.structural_proposal_formal_source_ids.size() ||
                    evidence.structural_proposal_formal_source_ids[proposal_index] != id) return false;
            } catch (...) { return false; }
        }
        if (role == AgentRole::Explorator && !evidence.unstaged_discovery_ids.empty() &&
            evidence.structural_proposal_ids.empty()) return false;
        const size_t prefix = std::string("source-").size();
        try {
            const size_t ordinal = static_cast<size_t>(std::stoul(id.substr(prefix)));
            if (ordinal >= evidence.source_agenda_declaration_names.size()) return false;
            // A source id is provenance, not a decorative label.  Demand that
            // the candidate text actually names the declaration from which it
            // claims to derive its corollary before letting it reach Lean.
            if (!objectStatementNamesSource(artifact_text, evidence.source_agenda_declaration_names[ordinal])) return false;
            if (ordinal < evidence.source_agenda_derived_statements.size() &&
                !objectStatementEquals(artifact_text, evidence.source_agenda_derived_statements[ordinal])) return false;
        } catch (...) { return false; }
        return locked_source_id.empty() || id == locked_source_id;
    }
    if (is_structural_proposal) {
        // A generator proposal is a falsifiable research lead, never a proof
        // obligation.  It can guide the three analytic roles but cannot be
        // handed to Lean until a staged source-N formalization has been made.
        if (role == AgentRole::Demonstrator) return false;
        try {
            const size_t ordinal = static_cast<size_t>(std::stoul(id.substr(std::string("proposal-").size())));
            if (ordinal >= evidence.structural_proposal_source_names.size()) return false;
            const auto& sources = evidence.structural_proposal_source_names[ordinal];
            if (sources.empty()) return false;
            bool grounded = false;
            for (const auto& source : sources)
                grounded = grounded || objectStatementNamesSource(artifact_text, source);
            if (!grounded) return false;
        } catch (...) { return false; }
        return locked_source_id.empty() || id == locked_source_id;
    }
    if (is_formal_source) return locked_source_id.empty() || id == locked_source_id;
    if (evidence.available) {
        return false;
    }
    // A local domain kernel is explicitly recorded in the run archive.  It is
    // admissible context, but never a Math_re source candidate or provenance.
    return id.empty() || id == "proper-time-piecewise-baseline" || id == "finite-odd-sum-baseline";
}

std::string normalizeSourcePlaceholder(std::string artifact_text, const MathReEvidence& evidence) {
    // The prompt explicitly tells the model to use an empty source id when no
    // topical corpus candidate exists. LFM commonly echoes the schema sample
    // "mre-source-N" instead. It is a placeholder, not provenance; erase it
    // before structural validation rather than falsely rejecting the formula.
    if (!evidence.available && evidence.structural_proposal_ids.empty() && evidence.source_agenda_ids.empty()) {
        // With no topical corpus candidate, every model-generated id is a
        // placeholder.  LFM may echo the schema text verbatim (for example
        // "mre-source-N or empty if ...") or copy a prior object id such as
        // "proposal".  Those strings are not source provenance and must not
        // make an otherwise intact contribution disappear.  Keep only the
        // two explicitly recorded local-kernel ids; they are run-local
        // context, not Math_re evidence.
        const std::string id = sourceCandidateId(artifact_text);
        if (id != "proper-time-piecewise-baseline" && id != "finite-odd-sum-baseline") {
            replaceJsonStringField(artifact_text, "math_re_candidate_id", "");
        }
    }
    return artifact_text;
}

std::string canonicalizeSourceDerivedStatement(std::string artifact_text, const MathReEvidence& evidence,
                                               bool* repaired) {
    // The source agenda is native Math_re evidence, not model prose.  Local
    // models can correctly select source-3 yet damage its long polymorphic
    // statement while copying it.  Preserve the role's independently written
    // critique, but restore the registered derived claim before validation.
    // This is a general provenance repair: it applies only to a known agenda
    // id with an explicit transformation, never to a free-form hypothesis.
    try {
        const std::string id = sourceCandidateId(artifact_text);
        if (id.rfind("source-", 0) != 0) return artifact_text;
        const size_t ordinal = static_cast<size_t>(std::stoul(id.substr(std::string("source-").size())));
        if (ordinal >= evidence.source_agenda_derived_statements.size()) return artifact_text;
        const std::string& expected = evidence.source_agenda_derived_statements[ordinal];
        if (expected.empty()) return artifact_text;
        const auto root = software_json::parse(artifact_text);
        const auto& objects = root.at("objects");
        if (objects.kind != software_json::Value::Kind::array_value || objects.array.size() != 1) return artifact_text;
        const std::string current = objects.array.front().at("statement").str();
        if (canonicalStatement(current) == canonicalStatement(expected)) return artifact_text;
        replaceJsonStringField(artifact_text, "statement", expected);
        replaceJsonStringField(artifact_text, "parent_statement", expected);
        if (repaired) *repaired = true;
    } catch (...) {
        // The schema validator records malformed replies as rejected; do not
        // manufacture a source claim from invalid JSON.
    }
    return artifact_text;
}

std::string stripNonDemonstratorVerification(std::string artifact_text, AgentRole role,
                                             bool source_worklist_active, bool* repaired) {
    if (!source_worklist_active || role == AgentRole::Demonstrator) return artifact_text;
    // The research roles may supply a hypothesis and critique, but the
    // scheduler owns the single Lean handoff.  Preserve their source-bound
    // statement while removing a model's accidental pseudo-proof payload.
    // Values are JSON strings, including escaped Lean source.  Use the
    // bounded string scanner above rather than a backtracking regex over an
    // untrusted LLM reply.
    const std::string original = artifact_text;
    replaceJsonStringField(artifact_text, "verification_request", "none");
    replaceJsonStringField(artifact_text, "numeric_lhs", "");
    replaceJsonStringField(artifact_text, "numeric_rhs", "");
    replaceJsonStringField(artifact_text, "lean_code", "");
    if (repaired && artifact_text != original) *repaired = true;
    return artifact_text;
}

std::string completeFalsifierProtocol(std::string text, const std::string& locked_statement, bool* repaired) {
    // Some LFM replies contain the complete counterexample object but omit only
    // envelope bookkeeping. Fill those empty protocol fields without touching
    // the claim, assumptions, or numeric expressions.
    if (text.find("\"role\":\"FALSIFICATOR\"") == std::string::npos ||
        text.find("\"objects\":") == std::string::npos) return text;
    if (text.find("\"research_kind\":") == std::string::npos) {
        const size_t objects = text.find("\"objects\":");
        text.insert(objects, "\"research_kind\":\"derived_variant\",\"parent_statement\":\"" +
            jsonEscape(locked_statement) + "\",\"math_re_candidate_id\":\"\",");
        if (repaired) *repaired = true;
    }
    if (text.find("\"lean_code\":") == std::string::npos) {
        const size_t root_end = text.rfind('}');
        const size_t object_end = root_end == std::string::npos ? std::string::npos : text.rfind('}', root_end - 1);
        if (object_end != std::string::npos) {
            text.insert(object_end, ",\"lean_code\":\"\"");
            if (repaired) *repaired = true;
        }
    }
    return text;
}

std::string affineCorrection(const std::vector<AxiomaArtifactRecord>& artifacts, const std::string& verification_text) {
    std::set<std::string> refuted;
    try {
        const auto report = software_json::parse(verification_text);
        for (const auto& result : report.at("results").array) {
            if (result.kind == software_json::Value::Kind::object_value && result.at("status").str() == "NUMERIC_COUNTEREXAMPLE")
                refuted.insert(result.at("statement").str());
        }
    } catch (...) { return {}; }
    const std::regex affine_sum(R"(^sum_\{i=1\}\^n\(([+-]?[0-9]*)i([+-][0-9]+)?\)$)");
    for (const auto& artifact : artifacts) {
        if (!artifact.structured) continue;
        try {
            const auto root = software_json::parse(artifact.raw_json);
            for (const auto& object : root.at("objects").array) {
                if (object.kind != software_json::Value::Kind::object_value) continue;
                const std::string statement = object.at("statement").str();
                if (!refuted.count(statement)) continue;
                const std::string lhs = object.at("numeric_lhs").str();
                std::smatch match;
                if (!std::regex_match(lhs, match, affine_sum)) continue;
                const std::string a_text = match[1].str();
                const int a = a_text.empty() || a_text == "+" ? 1 : (a_text == "-" ? -1 : std::stoi(a_text));
                const int b = match[2].matched ? std::stoi(match[2].str()) : 0;
                const int linear = a + 2 * b;
                const std::string rhs = "(" + std::to_string(a) + "*n^2" +
                    (linear >= 0 ? "+" : "") + std::to_string(linear) + "*n)/2";
                return "{\"role\":\"SYNTHESIZER\",\"status\":\"proposal\",\"summary\":\"Closed form derived from the refuted affine finite sum.\",\"research_kind\":\"derived_variant\",\"parent_statement\":\"" + jsonEscape(statement) + "\",\"math_re_candidate_id\":\"\"" +
                    "\",\"objects\":[{\"id\":\"corrected-affine-sum\",\"statement\":\"" + jsonEscape(lhs + "=" + rhs) +
                    "\",\"domain\":\"natural numbers n≥1\",\"assumptions\":[\"sum runs from i=1 to n\"],\"verification_request\":\"numeric\",\"numeric_lhs\":\"" + jsonEscape(lhs) +
                    "\",\"numeric_rhs\":\"" + jsonEscape(rhs) + "\",\"lean_code\":\"\"}]}";
            }
        } catch (...) { }
    }
    return {};
}
} // namespace

ResearchRunSummary ResearchCoordinator::run(const ResearchCoordinatorConfig& config) const {
    check(!config.output_root.empty(), "Axioma output root is required");
    check(!config.topic.empty(), "Axioma research topic is required");
    check(config.max_output_tokens >= 1 && config.max_output_tokens <= 4096, "Axioma token limit must be 1..4096");
    check(config.agent_count == 1 || config.agent_count == 2 || config.agent_count == 4,
          "Axioma agent count must be 1, 2, or 4");
    fs::create_directories(config.output_root);
    const fs::path run_dir = config.output_root / ("axioma_" + safeTimestamp());
    fs::create_directories(run_dir);
    writeText(run_dir / "research_topic.txt", config.topic);
    const MathReEvidence math_evidence = prepareMathReEvidence(
        config.source_database, run_dir, static_cast<uint64_t>(std::hash<std::string>{}(config.topic)), config.topic);
    AxiomaMemory persistent_memory(config.output_root / "axioma_memory.sqlite");
    const std::string prior_memory = persistent_memory.recallForTopic(config.topic);
    // Audit the exact cross-run handoff.  This makes learned context visible
    // to the user and prevents a model from silently relying on stale prose.
    const bool priority_discovery = !math_evidence.unstaged_discovery_ids.empty();
    writeText(run_dir / "PRIOR_MEMORY_INPUT.txt", prior_memory.empty()
        ? "No related structured prior run was recalled.\n"
        : (priority_discovery
            ? "Prior memory was recalled but withheld from the first round because a higher-priority unstaged Math_re discovery task is active.\n\n" + prior_memory
            : prior_memory));
    const bool source_formalizer_requested = automaticSourceFormalizerEnabled();
    // The formalizer must follow the team's selected source task, not run
    // ahead of the research roles on the first arbitrary scaffold.
    bool source_formalizer_seeded = false;

    LiteRtBackend backend(config.endpoint);
    backend.setTimeoutMs(config.timeout_ms);
    std::vector<AgentRole> roles = {AgentRole::Explorator, AgentRole::Analyticus,
                                    AgentRole::Falsificator, AgentRole::Demonstrator};
    roles.resize(static_cast<size_t>(config.agent_count));
    std::string prior = math_evidence.prompt_context;
    // A new corpus-priority task must not be overwritten by semantically
    // looser prose recalled from a prior run (for example an old source-1
    // affine-cancellation discussion that merely shares the word
    // "polynomial").  The memory remains in the run archive and returns in
    // later revision rounds once the new task has an accepted artifact.
    if (!priority_discovery && !prior_memory.empty()) prior += "\n" + prior_memory;
    std::string locked_statement;
    std::string local_baseline_statement;
    // A corpus declaration with no portable .olean is still a valid research
    // starting point. Lock the highest-ranked one for the research roles so
    // the local model cannot drift back to an unrelated familiar source-N
    // theorem. DEMONSTRATOR remains barred from turning this into Lean until
    // its module has been staged.
    std::string locked_source_id = !math_evidence.structural_proposal_ids.empty()
        ? math_evidence.structural_proposal_ids.front()
        : (math_evidence.unstaged_discovery_ids.empty() ? std::string{} : math_evidence.unstaged_discovery_ids.front());
    // If Math_re has already supplied a registered source transformation,
    // start the team from that explicit corollary.  This is deliberately
    // general: an empty derived statement remains an open research lead,
    // while a non-empty one is the concrete claim the team must review and
    // eventually hand to Lean.
    if (locked_source_id.empty()) {
        for (size_t index = 0; index < math_evidence.source_agenda_derived_statements.size(); ++index) {
            if (!math_evidence.source_agenda_derived_statements[index].empty() &&
                index < math_evidence.source_agenda_ids.size()) {
                locked_source_id = math_evidence.source_agenda_ids[index];
                break;
            }
        }
    }
    const auto lockedSourceBrief = [&]() {
        if (locked_source_id.empty()) return std::string{};
        std::string declaration;
        std::string derived_statement;
        if (locked_source_id.rfind("source-", 0) == 0) {
            try {
                const size_t index = static_cast<size_t>(std::stoul(locked_source_id.substr(7)));
                if (index < math_evidence.source_agenda_declaration_names.size()) declaration = math_evidence.source_agenda_declaration_names[index];
                if (index < math_evidence.source_agenda_derived_statements.size()) derived_statement = math_evidence.source_agenda_derived_statements[index];
            } catch (...) { }
        } else if (locked_source_id.rfind("discovery-", 0) == 0) {
            try {
                const size_t index = static_cast<size_t>(std::stoul(locked_source_id.substr(10)));
                if (index < math_evidence.discovery_declaration_names.size()) declaration = math_evidence.discovery_declaration_names[index];
            } catch (...) { }
        } else if (locked_source_id.rfind("proposal-", 0) == 0) {
            try {
                const size_t index = static_cast<size_t>(std::stoul(locked_source_id.substr(9)));
                if (index < math_evidence.structural_proposal_source_names.size()) {
                    const auto& sources = math_evidence.structural_proposal_source_names[index];
                    if (!sources.empty()) declaration = sources.front();
                }
            } catch (...) { }
        }
        return std::string("Source-guided formal work items. Use this exact source provenance only:\n") +
               "LOCKED_MATH_RE_SOURCE: " + locked_source_id + "\n" +
               "SOURCE_DECLARATION_NAME: " + declaration + "\n" +
               "Your one object statement must contain SOURCE_DECLARATION_NAME verbatim.\n" +
               (derived_statement.empty() ? std::string{} :
                   "Copy this DERIVED_STATEMENT verbatim into object.statement: " + derived_statement + "\n") +
               "For verification_request=none, numeric_lhs, numeric_rhs and lean_code must all be empty strings.\n";
    };
    bool all_structured = true;
    int structured_roles = 0;
    int completed = 0;
    std::vector<AxiomaArtifactRecord> artifacts;
    // A configured Math_re corpus is an explicit request for source-bound
    // discovery.  Never conceal a missing Lean module bundle by silently
    // replacing that path with a local domain template.
    const bool allow_local_domain_fallback = config.source_database.empty();
    const std::string physics_kernel = allow_local_domain_fallback ? properTimePhysicsKernel(config.topic) : std::string{};
    const std::string symbolic_kernel = physics_kernel.empty() ? finiteOddSumKernel(config.topic) : std::string{};
    const std::string local_kernel = !physics_kernel.empty() ? physics_kernel : symbolic_kernel;
    const std::string local_kernel_role = !physics_kernel.empty() ? "PHYSICS_KERNEL" :
        (!symbolic_kernel.empty() ? "MATH_KERNEL" : "");
    if (!local_kernel.empty()) {
        writeText(run_dir / (local_kernel_role + ".json"), local_kernel);
        artifacts.push_back({local_kernel_role, local_kernel_role + ".json", local_kernel, true, true,
                             !physics_kernel.empty() ? "local-physics" : "local-symbolic", 0});
        const VerificationRunSummary kernel_verification = verifyAxiomaRun(run_dir, {});
        const std::string kernel_report = readText(kernel_verification.report_path);
        const std::string accepted_kernel_statement = firstNumericallySurvivingStatement(kernel_report);
        if (!accepted_kernel_statement.empty()) {
            locked_statement = accepted_kernel_statement;
            local_baseline_statement = accepted_kernel_statement;
            prior += "\n--- LOCAL " + local_kernel_role + " (authoritative baseline, not a discovery) ---\n" + local_kernel;
            prior += "\n--- LOCAL KERNEL VERIFICATION ---\n" + kernel_report;
        }
    }
    std::ostringstream manifest;
    manifest << "{\n  \"format\": \"mre-axioma-run-v1\",\n  \"topic\": \"" << jsonEscape(config.topic)
             << "\",\n  \"endpoint\": \"" << jsonEscape(config.endpoint)
             << "\",\n  \"source_database\": \"" << jsonEscape(config.source_database.empty() ? "" : utf8(fs::absolute(config.source_database)))
             << "\",\n  \"math_re_module_report\": \"" << jsonEscape(math_evidence.report_path.filename().string())
             << "\",\n  \"math_re_source_readable\": " << (math_evidence.source_readable ? "true" : "false")
             << ",\n  \"math_re_lean_environment_ready\": " << (math_evidence.lean_environment_ready ? "true" : "false")
             << ",\n  \"math_re_candidate_available\": " << (math_evidence.available ? "true" : "false")
             << ",\n  \"math_re_source_formalizer_requested\": " << (source_formalizer_requested ? "true" : "false")
             << ",\n  \"math_re_source_formalizer_mode\": \""
             << (source_formalizer_requested ? "awaiting_team_selection" : "deferred_resource_budget") << "\""
             << ",\n  \"local_kernel\": \"" << local_kernel_role << "\""
             << ",\n  \"agent_count\": " << config.agent_count << ",\n  \"roles\": [\n";

    for (size_t index = 0; index < roles.size(); ++index) {
        const AgentRole role = roles[index];
        std::string locked_context;
        if (!locked_statement.empty()) locked_context += "\n\nLOCKED_CANDIDATE: " + locked_statement;
        if (!locked_source_id.empty()) locked_context += "\n\nLOCKED_SOURCE_CANDIDATE: " + locked_source_id;
        if (role == AgentRole::Demonstrator && locked_source_id.rfind("proposal-", 0) == 0) {
            try {
                const size_t proposal_index = static_cast<size_t>(std::stoul(locked_source_id.substr(std::string("proposal-").size())));
                if (proposal_index < math_evidence.structural_proposal_formal_source_ids.size() &&
                    !math_evidence.structural_proposal_formal_source_ids[proposal_index].empty())
                    locked_context += "\n\nDEMONSTRATOR_FORMAL_SOURCE: " + math_evidence.structural_proposal_formal_source_ids[proposal_index];
            } catch (...) { }
        }
        // The demonstrator needs the verified theorem, not a verbatim replay of
        // every earlier long-form answer.  A compact evidence hand-off avoids
        // exhausting the local model's output window before its single JSON
        // object is complete.
        std::string role_prior = compactEvidence(prior);
        if (!locked_source_id.empty() && locked_statement.empty()) {
            // Source triage is deliberately compact.  The previous broad
            // dossier mixed unrelated declarations with old role prose and
            // caused the local model to select a different discovery id even
            // when AXIOMA had locked one.  Preserve a short team trace while
            // making the exact source contract dominant.
            role_prior = lockedSourceBrief() + "\nRECENT TEAM TRACE:\n" + role_prior;
            if (role_prior.size() > 1700) role_prior.resize(1700);
        }
        if (role == AgentRole::Demonstrator && !locked_statement.empty()) {
            role_prior = "AUTHORITATIVE HAND-OFF: the following candidate survived local numeric tests. "
                "Reproduce it exactly as one verifiable object, or submit executable Lean only if you actually have it.\n"
                "LOCKED_CANDIDATE: " + locked_statement + "\n"
                "LATEST_VERIFICATION: " + compactEvidence(readText(run_dir / "verification_report.json"));
        }
        auto response = backend.infer({systemPrompt(role), researchPrompt(role, config.topic + locked_context, role_prior), config.max_output_tokens});
        bool repaired = false;
        auto normaliseAndCheck = [&](bool& did_repair) {
            std::string text = response.ok ? canonicalizeSourceDerivedStatement(
                                               normalizeSourcePlaceholder(normalizeResearchObject(response.text, &did_repair), math_evidence),
                                               math_evidence, &did_repair)
                                           : ("{\"error\":\"" + jsonEscape(response.error) + "\"}");
            if (response.ok && role == AgentRole::Falsificator) {
                text = completeFalsifierProtocol(std::move(text), locked_statement, &did_repair);
            }
            if (response.ok) text = stripNonDemonstratorVerification(std::move(text), role,
                                                                        !math_evidence.source_agenda_ids.empty(), &did_repair);
            bool valid = response.ok && isStructuredResearchObject(text);
            if (valid) {
                try { valid = software_json::parse(text).at("role").str() == roleName(role) &&
                                   satisfiesTopicNumericContract(text, config.topic) &&
                                   usesAvailableSourceCandidate(text, math_evidence, locked_source_id, role) &&
                                   !hasReversedProperTimeDerivation(text, config.topic) &&
                                   !(role == AgentRole::Explorator && sameNumericEncoding(text, local_kernel)); }
                catch (...) { valid = false; }
            }
            return std::pair<std::string, bool>{text, valid};
        };
        auto checked = normaliseAndCheck(repaired);
        std::string artifact_text = checked.first;
        bool structured = checked.second;
        bool retried = false;
        bool local_fallback = false;
        std::string first_response;
        if (!structured && response.ok) {
            // One bounded repair attempt gives the local model the exact contract
            // without turning a malformed answer into an unbounded retry loop.
            first_response = response.text;
            retried = true;
            std::string repair_instruction = "Your previous reply failed AXIOMA's machine checks. Retry once. Return only one complete JSON object; "
                "include exactly one objects entry with separate verification_request, numeric_lhs and numeric_rhs fields. ";
            if (role == AgentRole::Demonstrator) {
                repair_instruction += "Do not return an explanation alone: repeat the locked candidate as the one object and leave lean_code empty if no executable Lean proof exists. ";
            }
            if (hasReversedProperTimeDerivation(first_response, config.topic)) {
                repair_instruction += "Correct the derivation: dTau_i=dt_i*sqrt(1-(v_i/c)^2), never dt_i/sqrt(...). ";
            }
            response = backend.infer({systemPrompt(role), repair_instruction +
                researchPrompt(role, config.topic + locked_context, role_prior), config.max_output_tokens});
            repaired = false;
            checked = normaliseAndCheck(repaired);
            artifact_text = checked.first;
            structured = checked.second;
        }
        if (!structured && allow_local_domain_fallback) {
            const std::string fallback = role == AgentRole::Falsificator ? properTimeMeanVelocityCounterexample(config.topic) :
                properTimeRoleFallback(role, config.topic);
            if (!fallback.empty()) {
                artifact_text = fallback;
                structured = true;
                local_fallback = true;
            }
        }
        // A counterexample label contradicting the role's own "no
        // counterexample" text must never steer the team.  Preserve the raw
        // evidence, but downgrade only this self-contradictory label.
        bool status_corrected = false;
        if (structured && role == AgentRole::Falsificator &&
            artifact_text.find("\"status\":\"counterexample\"") != std::string::npos &&
            (containsCaseInsensitive(artifact_text, "no counterexample") ||
             containsCaseInsensitive(artifact_text, "not a counterexample") ||
             containsCaseInsensitive(artifact_text, "two calculations are equal"))) {
            artifact_text.replace(artifact_text.find("\"status\":\"counterexample\""),
                                  std::string("\"status\":\"counterexample\"").size(),
                                  "\"status\":\"inconclusive\"");
            status_corrected = true;
        }
        if (structured && role != AgentRole::Falsificator && !honorsLockedCandidate(artifact_text, locked_statement)) {
            // A role that silently changes a locally accepted theorem is not a
            // valid contribution to its verification or proof phase.
            structured = false;
        }
        // A model can be structurally valid yet still replace the locked
        // statement.  Apply the deterministic role kernel after that semantic
        // gate as well, so the recorded fallback is usable rather than being
        // discarded by the subsequent lock check.
        if (!structured && !local_fallback && allow_local_domain_fallback) {
            const std::string fallback = role == AgentRole::Falsificator ? properTimeMeanVelocityCounterexample(config.topic) :
                properTimeRoleFallback(role, config.topic);
            if (!fallback.empty()) {
                artifact_text = fallback;
                structured = true;
                local_fallback = true;
            }
        }
        if (structured && locked_source_id.empty() &&
            (!math_evidence.source_agenda_ids.empty() || !math_evidence.discovery_ids.empty() ||
             !math_evidence.structural_proposal_ids.empty())) {
            locked_source_id = sourceCandidateId(artifact_text);
        }
        // Only scheduler-accepted artifacts use the .json extension consumed
        // by the verifier. Rejected model output remains auditable, but cannot
        // become evidence or influence a later role by accident.
        const fs::path artifact = run_dir / (roleName(role) + (structured ? ".json" : ".rejected.txt"));
        if (repaired || retried) {
            writeText(run_dir / (roleName(role) + ".raw.txt"), retried ? first_response : response.text);
        }
        writeText(artifact, artifact_text);
        artifacts.push_back({roleName(role), artifact.filename().string(), artifact_text,
                             response.ok, structured, local_fallback ? "local-role-kernel" : response.backend, response.elapsed_ms});
        manifest << "    {\"role\":\"" << roleName(role) << "\",\"artifact\":\"" << artifact.filename().string()
                 << "\",\"service_ok\":" << (response.ok ? "true" : "false")
                 << ",\"structured\":" << (structured ? "true" : "false")
                 << ",\"syntax_repaired\":" << (repaired ? "true" : "false")
                 << ",\"retry_used\":" << (retried ? "true" : "false")
                 << ",\"local_fallback\":" << (local_fallback ? "true" : "false")
                 << ",\"status_corrected\":" << (status_corrected ? "true" : "false")
                 << ",\"backend\":\"" << jsonEscape(response.backend) << "\",\"elapsed_ms\":" << response.elapsed_ms << "}";
        if (index + 1 < roles.size()) manifest << ',';
        manifest << '\n';
        std::string local_feedback;
        if (structured) {
            // This is the actual hand-off between team members: a later role
            // sees Math_re's result, rather than trusting an earlier role's
            // narration about examples or counterexamples.
            const VerificationRunSummary interim = verifyAxiomaRun(run_dir, {});
            if (interim.queued > 0) {
                local_feedback = compactEvidence(readText(interim.report_path));
                if (locked_statement.empty()) locked_statement = firstNumericallySurvivingStatement(local_feedback);
            }
        }
        if (response.ok) ++completed;
        if (response.ok && structured) {
            prior += "\n--- " + roleName(role) + " (untrusted proposal) ---\n" + artifact_text;
            if (!local_feedback.empty()) prior += "\n--- Math_re local verification (authoritative) ---\n" + local_feedback;
            if (!locked_statement.empty()) prior += "\n--- LOCKED_CANDIDATE ---\n" + locked_statement;
            if (!locked_source_id.empty()) prior += "\n--- LOCKED_MATH_RE_SOURCE ---\n" + locked_source_id;
        } else if (response.ok) {
            prior += "\n--- " + roleName(role) + " rejected by AXIOMA schema/domain gate; do not use it as evidence. ---\n";
        }
        if (structured) ++structured_roles;
        all_structured = all_structured && structured;
    }
    // The source agenda is chosen by the accepted research artifacts, not by
    // a hard-coded first declaration.  Persist the vote even when formal
    // execution is deferred so a later scheduled run has an auditable target.
    SourceAgendaSelection source_selection = selectSourceAgenda(artifacts, math_evidence);
    // The checkbox-controlled source formalizer is a Math_re operation, not
    // an LLM fallback.  If a local model produced no valid triage artifact,
    // retain the failed artifacts for audit but let a verified construction
    // rule select its explicitly scaffolded source item.  This keeps the
    // Lean path usable without pretending that a malformed model reply made
    // the selection.
    if (source_formalizer_requested && source_selection.id.empty()) {
        const std::string native_source = firstNativeFormalizableSource(math_evidence);
        if (!native_source.empty()) {
            source_selection.id = native_source;
            source_selection.roles.push_back("MATH_RE_NATIVE_SCAFFOLD");
        }
    }
    writeSourceAgendaSelection(run_dir, source_selection);
    if (source_formalizer_requested && !source_selection.id.empty()) {
        source_formalizer_seeded = materializeSourceFormalizerSeed(run_dir, math_evidence, source_selection.id);
    }
    // A genuine collaboration cycle requires more than forwarding prose from
    // one role to the next.  Every role now receives the complete first-round
    // artifact set plus the independent verifier result, then gets exactly
    // one bounded chance to revise its own machine-checkable object.  A
    // rejected revision is retained for audit and cannot affect the outcome.
    const std::string first_round_report = readText(run_dir / "verification_report.json");
    const std::string first_round_bundle = compactEvidence(reportArtifactBundle(run_dir));
    writeText(run_dir / "REVIEW_INPUT.txt", first_round_report + "\n\n" + first_round_bundle);
    int accepted_revisions = 0;
    std::ostringstream revision_decisions;
    revision_decisions << "{\n  \"format\": \"mre-axioma-revision-decisions-v1\",\n  \"decisions\": [\n";
    bool first_revision_decision = true;
    for (const AgentRole role : roles) {
        const std::string name = roleName(role);
        const auto original = std::find_if(artifacts.begin(), artifacts.end(), [&](const AxiomaArtifactRecord& artifact) {
            return artifact.role == name;
        });
        if (original == artifacts.end() || !original->structured) continue;
        const std::string review_prompt =
            "REVISION ROUND. You must learn from the independent Math_re verification report and peer artifacts below. "
            "Return exactly one revised JSON object in the normal AXIOMA schema for your assigned role. Preserve LOCKED_CANDIDATE exactly. "
            "Correct a specific issue exposed by the report (claim/encoding/assumption/scope), or strengthen the test with a genuinely different executable check. "
            "For every NUMERIC_SURVIVED item, the field numeric_observation is authoritative. If your summary contradicts it, correct the summary and conclusion. "
            "For every Lean result, its compiler output is authoritative: repair the actual failed declaration or imports, never describe a proof that Lean rejected. "
            "If you are DEMONSTRATOR and the dossier contains MATH_RE_PROPOSAL_UNVERIFIED or a surviving candidate, make one bounded formalization attempt: preserve the exact statement, keep any numeric encoding, and put complete executable Lean 4 source in lean_code. "
            "Use only minimal imports needed by the declaration. A Lean-only revision is material when it repairs or adds executable lean_code. "
            "Do not merely restate the old answer, do not invent a proof, and leave lean_code empty unless it is executable Lean.\n\n"
            "YOUR FIRST-ROUND ARTIFACT:\n" + original->raw_json + "\n\n"
            "AUTHORITATIVE REVIEW INPUT:\n" + first_round_bundle +
            (locked_statement.empty() ? std::string{} : "\n\nLOCKED_CANDIDATE: " + locked_statement);
        LiteRtResponse revision = backend.infer({systemPrompt(role), review_prompt, config.max_output_tokens});
        bool repaired = false;
        std::string revision_text = revision.ok ? canonicalizeSourceDerivedStatement(
                                                   normalizeSourcePlaceholder(normalizeResearchObject(revision.text, &repaired), math_evidence),
                                                   math_evidence, &repaired)
                                               : ("{\"error\":\"" + jsonEscape(revision.error) + "\"}");
        if (revision.ok && role == AgentRole::Falsificator) {
            revision_text = completeFalsifierProtocol(std::move(revision_text), locked_statement, &repaired);
        }
        if (revision.ok) revision_text = stripNonDemonstratorVerification(std::move(revision_text), role,
                                                                            !math_evidence.source_agenda_ids.empty(), &repaired);
        bool accepted = revision.ok && isStructuredResearchObject(revision_text);
        std::string decision_reason = accepted ? "schema accepted" : (revision.ok ? "schema validation failed" : "local model request failed: " + revision.error);
        if (accepted) {
            try {
                accepted = software_json::parse(revision_text).at("role").str() == name &&
                    satisfiesTopicNumericContract(revision_text, config.topic) &&
                    usesAvailableSourceCandidate(revision_text, math_evidence, locked_source_id, role) &&
                    honorsLockedCandidate(revision_text, locked_statement) &&
                    !hasReversedProperTimeDerivation(revision_text, config.topic) &&
                    !hasProperTimeSemanticContradiction(revision_text, config.topic, role) &&
                    isMaterialRevision(original->raw_json, revision_text, config.topic, role);
                decision_reason = accepted ? "accepted: revised artifact is schema-valid, distinct, consistent with its verifier feedback, and queued for re-verification"
                                           : "rejected: role, topic contract, locked claim, semantic consistency, or material-change gate failed; prose-only changes without an executable verifier request do not count as learning";
            } catch (...) { accepted = false; }
        }
        const fs::path artifact = run_dir / (name + (accepted ? ".revision.json" : ".revision.rejected.txt"));
        writeText(artifact, revision_text);
        if (!first_revision_decision) revision_decisions << ",\n";
        first_revision_decision = false;
        revision_decisions << "    {\"role\":\"" << name << "\",\"original_artifact\":\""
                           << jsonEscape(original->artifact_path) << "\",\"revision_artifact\":\""
                           << jsonEscape(artifact.filename().string()) << "\",\"review_input\":\"REVIEW_INPUT.txt\",\"verifier_report\":\"verification_report.json\",\"accepted\":"
                           << (accepted ? "true" : "false") << ",\"reason\":\"" << jsonEscape(decision_reason) << "\"}";
        if (accepted) {
            artifacts.push_back({name + "_REVISION", artifact.filename().string(), revision_text, revision.ok, true,
                                 revision.backend, revision.elapsed_ms});
            ++accepted_revisions;
        }
    }
    revision_decisions << "\n  ]\n}\n";
    writeText(run_dir / "revision_decisions.json", revision_decisions.str());
    const std::string corrective = affineCorrection(artifacts, readText(run_dir / "verification_report.json"));
    if (!corrective.empty()) {
        const fs::path artifact = run_dir / "SYNTHESIZER.json";
        writeText(artifact, corrective);
        artifacts.push_back({"SYNTHESIZER", artifact.filename().string(), corrective, true, true, "local-symbolic", 0});
    }
    manifest << "  ],\n  \"revision_cycle\": {\"attempted\": " << roles.size()
             << ", \"accepted\": " << accepted_revisions << ", \"review_input\": \"REVIEW_INPUT.txt\"},\n"
             << "  \"math_re_source_selection\": \"math_re_source_selection.json\",\n"
             << "  \"math_re_selected_source_id\": \"" << jsonEscape(source_selection.id) << "\",\n"
             << "  \"math_re_source_formalizer_seeded\": " << (source_formalizer_seeded ? "true" : "false") << ",\n"
             << "  \"math_re_formal_worklist\": \"math_re_formal_worklist.json\",\n"
             << "  \"math_re_formalization_ledger\": \"math_re_formalization_ledger.json\",\n"
             << "  \"collaboration_graph\": \"collaboration_graph.json\",\n"
             << "  \"verification_note\": \"No model response is proof. Only Math_re numeric evaluation and Lean verification may set scientific result states.\"\n}\n";
    writeText(run_dir / "manifest.json", manifest.str());
    // Numeric requests are evaluated immediately by Math_re. Lean code, if a
    // local Lean installation is discoverable, is also verified here; otherwise
    // its report remains explicitly unproven rather than being trusted.
    const VerificationRunSummary verification = verifyAxiomaRun(run_dir, {});
    writeFormalizationLedger(run_dir);
    // A passing numerical check is useful evidence, but it is not by itself a
    // new result.  Make provenance and team agreement explicit so a supplied
    // baseline theorem cannot be presented as an autonomous discovery.
    int derived_variants = 0;
    for (const auto& artifact : artifacts) {
        if (!artifact.structured) continue;
        try {
            const auto root = software_json::parse(artifact.raw_json);
            if (root.object.count("research_kind") && root.at("research_kind").kind == software_json::Value::Kind::string_value &&
                root.at("research_kind").text == "derived_variant") ++derived_variants;
        } catch (...) { }
    }
    std::string verification_text;
    try {
        std::ifstream input(verification.report_path, std::ios::binary);
        verification_text.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    } catch (...) { }
    std::map<std::string, std::pair<int, int>> numerical_votes;
    std::set<std::string> formally_proven_statements;
    int refuted_counterhypotheses = 0;
    try {
        const auto verification_root = software_json::parse(verification_text);
        const auto& results = verification_root.at("results");
        if (results.kind == software_json::Value::Kind::array_value) {
            for (const auto& result : results.array) {
                if (result.kind != software_json::Value::Kind::object_value) continue;
                const std::string statement = result.at("statement").str();
                const std::string status = result.at("status").str();
                const std::string scope = result.at("scope").str();
                if (status == "NUMERIC_SURVIVED" && result.at("role").str() != "PHYSICS_KERNEL" &&
                    result.at("role").str() != "MATH_KERNEL") ++numerical_votes[statement].first;
                if (status == "FORMALLY_PROVEN") formally_proven_statements.insert(statement);
                if (status == "NUMERIC_COUNTEREXAMPLE" && scope == "counterhypothesis") ++refuted_counterhypotheses;
                if (status == "NUMERIC_COUNTEREXAMPLE" && scope != "counterhypothesis") ++numerical_votes[statement].second;
            }
        }
    } catch (...) { }
    int team_confirmed_candidates = 0;
    int confirmed_local_baselines = 0;
    int confirmed_user_baselines = 0;
    int formally_proven_team_candidates = 0;
    int formally_proven_local_baselines = 0;
    int formally_proven_user_baselines = 0;
    int preliminary_numeric_candidates = 0;
    for (const auto& [statement, votes] : numerical_votes) {
        if (votes.first > 0 && votes.second == 0) ++preliminary_numeric_candidates;
        if (votes.first >= 2 && votes.second == 0) {
            const bool formal = formally_proven_statements.count(statement) > 0;
            if (!local_baseline_statement.empty() && canonicalStatement(statement) == canonicalStatement(local_baseline_statement)) {
                ++confirmed_local_baselines;
                if (formal) ++formally_proven_local_baselines;
            } else if (canonicalStatement(config.topic).find(canonicalStatement(statement)) != std::string::npos) {
                ++confirmed_user_baselines;
                if (formal) ++formally_proven_user_baselines;
            } else {
                ++team_confirmed_candidates;
                if (formal) ++formally_proven_team_candidates;
            }
        }
    }
    const bool source_bound_team = !locked_source_id.empty() &&
        (std::find(math_evidence.source_agenda_ids.begin(), math_evidence.source_agenda_ids.end(), locked_source_id) != math_evidence.source_agenda_ids.end() ||
         std::find(math_evidence.discovery_ids.begin(), math_evidence.discovery_ids.end(), locked_source_id) != math_evidence.discovery_ids.end() ||
         std::find(math_evidence.structural_proposal_ids.begin(), math_evidence.structural_proposal_ids.end(), locked_source_id) != math_evidence.structural_proposal_ids.end());
    const std::string selected_work_kind = sourceWorkItemKind(math_evidence, source_selection.id);
    const bool selected_derived_corollary = selected_work_kind == "source_derived_corollary";
    const std::string provenance = source_bound_team ? "SOURCE_BOUND" : "TOPIC_DERIVED";
    const std::string outcome = formally_proven_team_candidates > 0 ? provenance + "_CANDIDATE_FORMALLY_PROVEN" :
                                (formally_proven_local_baselines > 0 ? "LOCAL_BASELINE_FORMALLY_PROVEN" :
                                 (formally_proven_user_baselines > 0 ? "USER_SUPPLIED_BASELINE_FORMALLY_PROVEN" :
                                  (team_confirmed_candidates > 0 ? provenance + "_CANDIDATE_NUMERIC" :
                                   (confirmed_local_baselines > 0 ? "LOCAL_BASELINE_CONFIRMED_NUMERIC" :
                                    (confirmed_user_baselines > 0 ? "USER_SUPPLIED_BASELINE_CONFIRMED_NUMERIC" :
                                  (selected_derived_corollary ? "SOURCE_DERIVED_COROLLARY_AWAITING_LEAN" :
                                   (derived_variants == 0 ? provenance + "_BASELINE_ANALYSIS" :
                                    provenance + "_CANDIDATE_UNVERIFIED")))))));
    std::ostringstream team_report;
    team_report << "{\n  \"format\": \"mre-axioma-team-outcome-v1\",\n"
                << "  \"outcome\": \"" << outcome << "\",\n"
                << "  \"provenance\": \"" << provenance << "\",\n"
                << "  \"structured_roles\": " << structured_roles << ",\n"
                << "  \"math_re_source_declarations\": " << math_evidence.source_declarations << ",\n"
                << "  \"math_re_source_candidate\": \"" << jsonEscape(locked_source_id) << "\",\n"
                << "  \"math_re_selected_work_kind\": \"" << jsonEscape(selected_work_kind) << "\",\n"
                << "  \"math_re_source_selection_votes\": " << source_selection.roles.size() << ",\n"
                << "  \"derived_variant_roles\": " << derived_variants << ",\n"
                << "  \"preliminary_numeric_candidates\": " << preliminary_numeric_candidates << ",\n"
                << "  \"team_confirmed_candidates\": " << team_confirmed_candidates << ",\n"
                << "  \"confirmed_local_baselines\": " << confirmed_local_baselines << ",\n"
                << "  \"confirmed_user_baselines\": " << confirmed_user_baselines << ",\n"
                << "  \"formally_proven_team_candidates\": " << formally_proven_team_candidates << ",\n"
                << "  \"formally_proven_local_baselines\": " << formally_proven_local_baselines << ",\n"
                << "  \"formally_proven_user_baselines\": " << formally_proven_user_baselines << ",\n"
                << "  \"refuted_counterhypotheses\": " << refuted_counterhypotheses << ",\n"
                << "  \"verification_tasks\": " << verification.queued << ",\n"
                << "  \"formally_proven\": " << verification.formally_proven << ",\n"
                << "  \"interpretation\": \"";
    if (outcome == "USER_SUPPLIED_BASELINE_FORMALLY_PROVEN")
        team_report << "The team numerically confirmed an equation supplied in the research topic and Lean formally verified the submitted theorem; this is a validated baseline, not a new discovery.";
    else if (outcome == "LOCAL_BASELINE_FORMALLY_PROVEN")
        team_report << "The team confirmed a known local baseline and Lean formally verified the submitted theorem; this is validation evidence, not a new discovery.";
    else if (outcome.ends_with("_CANDIDATE_FORMALLY_PROVEN"))
        team_report << "A derived candidate survived independent local testing and Lean formally verified the submitted theorem.";
    else if (outcome == "LOCAL_BASELINE_CONFIRMED_NUMERIC" && refuted_counterhypotheses > 0)
        team_report << "The team independently confirmed a known local baseline numerically and refuted its submitted counterhypothesis; this is validation evidence, not a new discovery, and remains unproven until Lean verifies it.";
    else if (outcome == "LOCAL_BASELINE_CONFIRMED_NUMERIC")
        team_report << "The team independently confirmed a known local baseline numerically; this is validation evidence, not a new discovery, and remains unproven until Lean verifies it.";
    else if (outcome == "USER_SUPPLIED_BASELINE_CONFIRMED_NUMERIC")
        team_report << "The team numerically confirmed an equation already supplied in the research topic; this is validation evidence, not a new discovery, and remains unproven until Lean verifies it.";
    else if (outcome == "SOURCE_DERIVED_COROLLARY_AWAITING_LEAN")
        team_report << "The team selected a source-derived Math_re corollary by consensus. Its construction is explicit, but it remains unproven until the linked Lean scaffold verifies.";
    else if (outcome.ends_with("_BASELINE_ANALYSIS")) team_report << "The team analysed the topic but did not derive a new candidate.";
    else if (outcome.ends_with("_CANDIDATE_NUMERIC") && refuted_counterhypotheses > 0)
        team_report << "A derived candidate survived independent local numerical tests and its submitted counterhypothesis was refuted separately; it remains unproven until Lean verifies it.";
    else if (outcome.ends_with("_CANDIDATE_NUMERIC"))
        team_report << "A derived candidate survived independent local numerical tests; no submitted counterhypothesis was refuted in this run, and it remains unproven until Lean verifies it.";
    else if (preliminary_numeric_candidates > 0)
        team_report << "At least one candidate survived local numerical testing, but it lacks the two independent structured role confirmations required for a team result.";
    else team_report << "A derived candidate was proposed but has no surviving local numerical evidence yet.";
    team_report << "\"\n}\n";
    writeText(run_dir / "team_outcome.json", team_report.str());
    // Preserve the evidence flow as data, not merely prose in the individual
    // responses.  This makes it possible to audit which proposals were
    // accepted, rejected, locally completed, and actually verified.
    std::ostringstream graph;
    graph << "{\n  \"format\": \"mre-axioma-collaboration-graph-v1\",\n  \"nodes\": [\n"
          << "    {\"id\":\"math_re_dossier\",\"kind\":\"source_context\",\"path\":\""
          << jsonEscape(math_evidence.report_path.filename().string()) << "\"}";
    if (!local_kernel_role.empty()) {
        graph << ",\n    {\"id\":\"" << jsonEscape(local_kernel_role)
              << "\",\"kind\":\"local_baseline\",\"statement\":\""
              << jsonEscape(local_baseline_statement) << "\"}";
    }
    for (const auto& artifact : artifacts) {
        if (artifact.role == local_kernel_role) continue;
        graph << ",\n    {\"id\":\"" << jsonEscape(artifact.role) << "\",\"kind\":\"role_artifact\",\"path\":\""
              << jsonEscape(artifact.artifact_path) << "\",\"accepted\":" << (artifact.structured ? "true" : "false")
              << ",\"backend\":\"" << jsonEscape(artifact.backend) << "\"}";
    }
    graph << ",\n    {\"id\":\"verification\",\"kind\":\"verification_report\",\"path\":\"verification_report.json\"}"
          << ",\n    {\"id\":\"outcome\",\"kind\":\"team_outcome\",\"path\":\"team_outcome.json\"}\n  ],\n  \"edges\": [\n";
    bool first_edge = true;
    auto edge = [&](const std::string& from, const std::string& to, const std::string& relation) {
        if (!first_edge) graph << ",\n";
        first_edge = false;
        graph << "    {\"from\":\"" << jsonEscape(from) << "\",\"to\":\"" << jsonEscape(to)
              << "\",\"relation\":\"" << jsonEscape(relation) << "\"}";
    };
    for (const auto& artifact : artifacts) {
        if (artifact.role != local_kernel_role) edge("math_re_dossier", artifact.role, "context_for");
        if (!local_kernel_role.empty() && artifact.role != local_kernel_role) edge(local_kernel_role, artifact.role, "baseline_for");
        if (artifact.structured) edge(artifact.role, "verification", "submitted_for_verification");
    }
    edge("verification", "outcome", "evidence_for");
    graph << "\n  ]\n}\n";
    writeText(run_dir / "collaboration_graph.json", graph.str());
    persistent_memory.storeRun(run_dir.filename().string(), config.topic, config.endpoint,
                               completed, all_structured, artifacts);
    return {run_dir, completed, structured_roles, all_structured, verification.queued, verification.formally_proven};
}

fs::path ResearchCoordinator::exportHtmlReport(const fs::path& run_directory, const std::string& endpoint,
                                               int max_output_tokens) {
    check(fs::is_directory(run_directory), "AXIOMA run directory does not exist: " + utf8(run_directory));
    check(fs::is_regular_file(run_directory / "manifest.json"), "AXIOMA run manifest is missing");
    check(max_output_tokens >= 128 && max_output_tokens <= 4096, "HTML report token budget must be 128..4096");

    const std::string evidence = reportArtifactBundle(run_directory);
    const std::string topic = readText(run_directory / "research_topic.txt");
    const std::string system =
        "You are the audit analyst for a local mathematical research system. Produce a concise German assessment based ONLY on the supplied run artifacts. "
        "Separate (1) verified machine facts, (2) role proposals, and (3) limitations. Never call numerical tests a proof. "
        "Explicitly flag local_fallback roles, missing Lean verification, invalid or missing source provenance, and claims not actually tested. "
        "End with concrete next technical steps. Do not use HTML, Markdown tables, or invent facts.";
    const std::string prompt = "Research topic:\n" + topic + "\n\nRun artifacts:\n" + compactEvidence(evidence);
    LiteRtBackend backend(endpoint);
    const LiteRtResponse assessment = backend.infer({system, prompt, max_output_tokens});
    const std::string analysis = assessment.ok ? assessment.text :
        "Die lokale LLM-Auswertung war nicht verfügbar. Der maschinelle Teil dieses Berichts bleibt vollständig; Ursache: " + assessment.error;
    writeText(run_directory / "llm_assessment.txt", analysis + "\n");

    std::ostringstream html;
    html << "<!doctype html><html lang=\"de\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
         << "<title>AXIOMA – Forschungsauswertung</title><style>"
         << "body{margin:0;background:#10151c;color:#e8edf2;font:16px/1.55 Segoe UI,Arial,sans-serif}main{max-width:1100px;margin:auto;padding:36px 24px 64px}"
         << "h1{margin:0 0 4px;color:#8ed0ff}h2{margin-top:30px;color:#b8e6c9}small,.muted{color:#9eabb8}.card{background:#18212c;border:1px solid #2a3a4b;border-radius:10px;padding:18px;margin:16px 0}"
         << "pre{white-space:pre-wrap;word-break:break-word;background:#0d131a;border-radius:7px;padding:14px;overflow:auto}details{background:#141c25;border:1px solid #293a4a;border-radius:7px;padding:10px;margin:9px 0}summary{cursor:pointer;color:#b8e6c9}"
         << "</style></head><body><main><h1>AXIOMA – vollständige Forschungsauswertung</h1><p class=\"muted\">Lokal erzeugt am "
         << htmlEscape(currentTimestamp()) << " · Lauf: " << htmlEscape(utf8(fs::absolute(run_directory))) << "</p>"
         << "<section class=\"card\"><h2>Forschungsthema</h2><pre>" << htmlEscape(topic) << "</pre></section>"
         << "<section class=\"card\"><h2>LLM-Auswertung</h2><p class=\"muted\">Modell: " << htmlEscape(assessment.ok ? assessment.backend : "nicht verfügbar")
         << ". Diese Einordnung ist keine Verifikation.</p><pre>" << htmlEscape(analysis) << "</pre></section>"
         << "<section class=\"card\"><h2>Maschinell erzeugter Teamstatus</h2><pre>" << htmlEscape(readText(run_directory / "team_outcome.json")) << "</pre></section>"
         << "<section class=\"card\"><h2>Verifikationsbericht</h2><p class=\"muted\">Nur FORMALLY_PROVEN ist ein Lean-Beweis. NUMERIC_SURVIVED ist ein begrenzter numerischer Test.</p><pre>"
         << htmlEscape(readText(run_directory / "verification_report.json")) << "</pre></section>"
         << "<section class=\"card\"><h2>Vollständige Artefakte</h2>";
    const std::array<const char*, 17> artifact_names = {
        "manifest.json", "math_re_module_report.json", "EXPLORATOR.json", "ANALYTICUS.json", "FALSIFICATOR.json",
        "DEMONSTRATOR.json", "DEMONSTRATOR.revision.json", "PHYSICS_KERNEL.json", "REVIEW_INPUT.txt", "revision_decisions.json", "collaboration_graph.json", "llm_assessment.txt",
        "math_re_formal_worklist.json", "math_re_source_selection.json", "DEMONSTRATOR.source_formalizer.json",
        "math_re_formalization_ledger.json", "PRIOR_MEMORY_INPUT.txt"
    };
    for (const char* name : artifact_names) {
        const fs::path artifact = run_directory / name;
        if (fs::is_regular_file(artifact)) html << "<details><summary>" << htmlEscape(name) << "</summary><pre>"
                                                    << htmlEscape(readText(artifact)) << "</pre></details>";
    }
    html << "</section><p class=\"muted\">Der Bericht bindet keine externen Inhalte nach und kann offline geöffnet werden.</p></main></body></html>";
    const fs::path result = run_directory / "axioma_report.html";
    writeText(result, html.str());
    return result;
}

int ResearchCoordinator::selftest(const fs::path& output_root) {
    check(!output_root.empty(), "Axioma selftest output root is required");
    const fs::path dir = output_root / "axioma-selftest";
    fs::create_directories(dir);
    const std::string quoted = "A \"quoted\" line\nwith UTF-8: ä";
    const std::string escaped = jsonEscape(quoted);
    const auto parsed = software_json::parse("{\"value\":\"" + escaped + "\"}");
    check(parsed.at("value").str() == quoted, "Axioma JSON escaping round-trip failed");
    const std::string object = "{\"role\":\"EXPLORATOR\",\"status\":\"proposal\",\"summary\":\"x\",\"research_kind\":\"baseline_analysis\",\"parent_statement\":\"\",\"math_re_candidate_id\":\"\",\"objects\":[{\"id\":\"selftest\",\"statement\":\"x=x\",\"domain\":\"integers\",\"assumptions\":[],\"verification_request\":\"numeric\",\"numeric_lhs\":\"x\",\"numeric_rhs\":\"x\",\"lean_code\":\"\"}]}";
    check(isStructuredResearchObject(object), "Axioma protocol rejected valid structured object");
    check(!isStructuredResearchObject("not json"), "Axioma protocol accepted invalid object");
    const std::string none_with_evidence = "{\"role\":\"EXPLORATOR\",\"status\":\"proposal\",\"summary\":\"x\",\"research_kind\":\"baseline_analysis\",\"parent_statement\":\"\",\"math_re_candidate_id\":\"\",\"objects\":[{\"id\":\"none\",\"statement\":\"x=x\",\"domain\":\"integers\",\"assumptions\":[],\"verification_request\":\"none\",\"numeric_lhs\":\"x\",\"numeric_rhs\":\"x\",\"lean_code\":\"\"}]}";
    check(!isStructuredResearchObject(none_with_evidence), "Axioma protocol accepted unverifiable object carrying numeric evidence");
    const std::string prose_only = "{\"role\":\"EXPLORATOR\",\"status\":\"proposal\",\"summary\":\"first prose\",\"research_kind\":\"derived_variant\",\"parent_statement\":\"\",\"math_re_candidate_id\":\"source-0\",\"objects\":[{\"id\":\"prose\",\"statement\":\"source relation\",\"domain\":\"Math_re\",\"assumptions\":[],\"verification_request\":\"none\",\"numeric_lhs\":\"\",\"numeric_rhs\":\"\",\"lean_code\":\"\"}]}";
    const std::string prose_only_changed = "{\"role\":\"EXPLORATOR\",\"status\":\"proposal\",\"summary\":\"changed prose\",\"research_kind\":\"derived_variant\",\"parent_statement\":\"\",\"math_re_candidate_id\":\"source-0\",\"objects\":[{\"id\":\"prose-2\",\"statement\":\"changed source relation\",\"domain\":\"Math_re\",\"assumptions\":[],\"verification_request\":\"none\",\"numeric_lhs\":\"\",\"numeric_rhs\":\"\",\"lean_code\":\"\"}]}";
    check(!isMaterialRevision(prose_only, prose_only_changed, "Affine cancellation", AgentRole::Explorator),
          "Axioma accepted a prose-only revision as verifier-driven learning");
    bool repaired = false;
    const std::string malformed = "{\"role\":\"EXPLORATOR\",\"status\":\"proposal\",\"summary\":\"x\",\"research_kind\":\"baseline_analysis\",\"parent_statement\":\"\",\"math_re_candidate_id\":\"\"}, {\"id\":\"one\",\"statement\":\"x=x\",\"domain\":\"integers\",\"assumptions\":[],\"verification_request\":\"numeric\",\"numeric_lhs\":\"x\",\"numeric_rhs\":\"x\"}";
    const std::string normalised = normalizeResearchObject(malformed, &repaired);
    check(repaired && isStructuredResearchObject(normalised), "Axioma protocol did not repair the known LFM3 wrapper typo");
    const std::string source_two_objects =
        "{\"role\":\"EXPLORATOR\",\"status\":\"proposal\",\"summary\":\"source hand-off\",\"research_kind\":\"derived_variant\",\"parent_statement\":\"iterate_algebraMap\",\"math_re_candidate_id\":\"source-1\",\"objects\":[{\"id\":\"source-1\",\"statement\":\"iterate_algebraMap corollary\",\"domain\":\"Math_re\",\"assumptions\":[],\"verification_request\":\"none\",\"lean_code\":\"\"},{\"id\":\"spurious\"}]}";
    const std::string source_normalised = normalizeResearchObject(source_two_objects, &repaired);
    check(repaired && isStructuredResearchObject(source_normalised) &&
          source_normalised.find("\"numeric_lhs\":\"\"") != std::string::npos &&
          source_normalised.find("\"numeric_rhs\":\"\"") != std::string::npos,
          "Axioma protocol did not preserve a one-object source hand-off with omitted empty numeric fields");

    // Regression: an independently verified constant calculation must correct
    // a contradictory DEMONSTRATOR narrative through the ordinary four-role
    // run and ordinary revision loop, not through a formula-specific shortcut.
    const std::string statement = "Delta_tau_A_minus_B = sum_i dt_i * (1 - sqrt(1 - (v_i/c)^2)) with sum_i v_i dt_i = 0";
    const auto reply = [&](const std::string& role, const std::string& status, const std::string& summary,
                           const std::string& id, const std::string& lhs, const std::string& rhs,
                           const std::string& object_statement = {}) {
        return "{\"role\":\"" + role + "\",\"status\":\"" + status + "\",\"summary\":\"" + jsonEscape(summary) +
            "\",\"research_kind\":\"baseline_analysis\",\"parent_statement\":\"" + jsonEscape(statement) +
            "\",\"math_re_candidate_id\":\"\",\"objects\":[{\"id\":\"" + id + "\",\"statement\":\"" +
            jsonEscape(object_statement.empty() ? statement : object_statement) + "\",\"domain\":\"proper time\",\"assumptions\":[\"piecewise constant speeds\"],\"verification_request\":\"numeric\",\"numeric_lhs\":\"" +
            lhs + "\",\"numeric_rhs\":\"" + rhs + "\",\"lean_code\":\"\"}]}";
    };
    const std::vector<std::string> scripted = {
        reply("EXPLORATOR", "proposal", "A distinct closed-trip calculation supports the candidate.", "explorer-split", "10-(5*sqrt(1-0.6^2)+5*sqrt(1-(-0.6)^2))+0", "2"),
        reply("ANALYTICUS", "proposal", "Splitting a constant-speed segment preserves its contribution.", "analytic-split", "5*(1-sqrt(1-0.6^2))", "2*(1-sqrt(1-0.6^2))+3*(1-sqrt(1-0.6^2))"),
        reply("FALSIFICATOR", "counterexample", "At 0.8 and 0.6, equal total duration gives unequal values.", "profile-counterexample", "10*(1-sqrt(1-0.8^2))", "10*(1-sqrt(1-0.6^2))", "False counterhypothesis: equal total duration implies equal clock difference."),
        reply("DEMONSTRATOR", "proposal", "The calculation is 3.0, so the formula is not universally true.", "unequal-segments", "7-(4*sqrt(1-0.6^2)+3*sqrt(1-(-0.8)^2))", "2"),
        reply("EXPLORATOR", "proposal", "A distinct closed-trip calculation supports the candidate.", "explorer-split", "10-(5*sqrt(1-0.6^2)+5*sqrt(1-(-0.6)^2))+0", "2"),
        reply("ANALYTICUS", "proposal", "Splitting a constant-speed segment preserves its contribution.", "analytic-split", "5*(1-sqrt(1-0.6^2))", "2*(1-sqrt(1-0.6^2))+3*(1-sqrt(1-0.6^2))"),
        reply("FALSIFICATOR", "counterexample", "At 0.8 and 0.6, equal total duration gives unequal values.", "profile-counterexample", "10*(1-sqrt(1-0.8^2))", "10*(1-sqrt(1-0.6^2))", "False counterhypothesis: equal total duration implies equal clock difference."),
        reply("DEMONSTRATOR", "proposal", "Verifier result for unequal-segments is LHS=2 and RHS=2; the calculation supports the candidate.", "unequal-segments", "7-(4*sqrt(1-0.6^2)+3*sqrt(1-(-0.8)^2))", "2")
    };
    const fs::path mock_script = dir / "revision_regression_responses.json";
    std::ostringstream script;
    script << "[";
    for (size_t index = 0; index < scripted.size(); ++index) {
        if (index) script << ',';
        script << "{\"ok\":true,\"backend\":\"deterministic-regression\",\"text\":\"" << jsonEscape(scripted[index]) << "\"}";
    }
    script << "]\n";
    writeText(mock_script, script.str());
    ResearchCoordinatorConfig regression;
    regression.output_root = dir / "revision-regression";
    regression.endpoint = "mockfile://" + utf8(mock_script);
    regression.topic = "Zeitdifferenz idealer Uhren: vergleiche Rundreisen gleicher Gesamtdauer mit unterschiedlichen Geschwindigkeitsprofilen.";
    regression.agent_count = 4;
    const ResearchRunSummary run = ResearchCoordinator{}.run(regression);
    const std::string review_input = readText(run.run_directory / "REVIEW_INPUT.txt");
    const std::string decisions = readText(run.run_directory / "revision_decisions.json");
    const std::string final_report = readText(run.run_directory / "verification_report.json");
    check(review_input.find("DEMONSTRATOR") != std::string::npos && review_input.find("LHS=2") != std::string::npos &&
          review_input.find("RHS=2") != std::string::npos, "Revision regression did not hand verifier values to DEMONSTRATOR");
    check(fs::is_regular_file(run.run_directory / "DEMONSTRATOR.revision.json"),
          "Revision regression did not accept the corrected DEMONSTRATOR artifact");
    check(decisions.find("\"role\":\"DEMONSTRATOR\"") != std::string::npos && decisions.find("\"accepted\":true") != std::string::npos &&
          decisions.find("verification_report.json") != std::string::npos, "Revision regression did not record accepted verifier-linked decision");
    check(final_report.find("\"role\":\"DEMONSTRATOR\"") != std::string::npos &&
          final_report.find("NUMERIC_SURVIVED") != std::string::npos && final_report.find("LHS=2") != std::string::npos,
          "Revision regression did not preserve NUMERIC_SURVIVED for the corrected constant calculation");
    // Source-derived work must remain distinguishable from a free-form
    // hypothesis all the way to outcome construction.  This tiny fixture
    // guards the worklist metadata without requiring the 1.4 GB corpus.
    MathReEvidence source_fixture;
    source_fixture.formal_worklist_path = dir / "source-kind-worklist.json";
    writeText(source_fixture.formal_worklist_path,
              "{\"items\":[{\"id\":\"source-1\",\"kind\":\"source_derived_corollary\"},"
              "{\"id\":\"source-2\",\"kind\":\"source_research_lead\"}]}\n");
    check(sourceWorkItemKind(source_fixture, "source-1") == "source_derived_corollary" &&
          sourceWorkItemKind(source_fixture, "source-2") == "source_research_lead",
          "Axioma lost source-worklist provenance classification");
    writeText(dir / "result.txt", "AXIOMA_PROTOCOL_SELFTEST_OK\n");
    return 0;
}

} // namespace mre::axioma
