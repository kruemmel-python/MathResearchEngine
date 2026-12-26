#include "verification_bridge.hpp"

#include "agent_protocol.hpp"
#include "litert_backend.hpp"
#include "numeric_evaluator.hpp"
#include "software_json.hpp"
#include "verifier.hpp"

namespace mre::axioma {
namespace {

struct Task {
    std::string role;
    std::string artifact;
    std::string origin;
    std::string math_re_candidate_id;
    std::string id;
    std::string statement;
    std::string domain;
    std::string request;
    std::string numeric_lhs;
    std::string numeric_rhs;
    std::string lean_code;
};

std::string readText(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    check(static_cast<bool>(input), "Cannot read Axioma artifact: " + utf8(path));
    std::ostringstream content;
    content << input.rdbuf();
    return content.str();
}

void writeText(const fs::path& path, const std::string& content) {
    std::ofstream output(path, std::ios::binary);
    check(static_cast<bool>(output), "Cannot write Axioma verification report: " + utf8(path));
    output << content;
    check(static_cast<bool>(output), "Cannot finish Axioma verification report: " + utf8(path));
}

std::string optionalString(const software_json::Value& object, const std::string& name) {
    const auto it = object.object.find(name);
    return it != object.object.end() && it->second.kind == software_json::Value::Kind::string_value ? it->second.text : "";
}

std::vector<Task> collectTasks(const fs::path& run_directory) {
    std::vector<Task> tasks;
    for (const auto& entry : fs::directory_iterator(run_directory)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".json" || entry.path().filename() == "manifest.json" ||
            entry.path().filename().string().find(".rejected.") != std::string::npos) continue;
        try {
            const auto root = software_json::parse(readText(entry.path()));
            if (root.kind != software_json::Value::Kind::object_value) continue;
            // The assigned role is owned by the scheduler and encoded in the
            // artifact filename; a model may not relabel its own task.
            // Revision-cycle artifacts retain the owning role as the first
            // filename component (for example EXPLORATOR.revision.json). A
            // revision is verified independently, but it cannot relabel
            // itself as another role.
            std::string role = entry.path().stem().string();
            if (const size_t separator = role.find('.'); separator != std::string::npos) role.resize(separator);
            if (optionalString(root, "role") != role) continue;
            const auto& objects = root.at("objects");
            if (objects.kind != software_json::Value::Kind::array_value) continue;
            for (const auto& object : objects.array) {
                if (object.kind != software_json::Value::Kind::object_value) continue;
                Task task{role, entry.path().filename().string(), optionalString(root, "origin"), optionalString(root, "math_re_candidate_id"),
                          optionalString(object, "id"), optionalString(object, "statement"),
                          optionalString(object, "domain"), optionalString(object, "verification_request"),
                          optionalString(object, "numeric_lhs"), optionalString(object, "numeric_rhs"),
                          optionalString(object, "lean_code")};
                if (task.id.empty() || task.statement.empty() ||
                    (task.request != "lean" && task.request != "numeric")) continue;
                // A DEMONSTRATOR often supplies an executable Lean draft
                // together with a numeric encoding.  These are complementary
                // checks: keep the numeric counterexample search and enqueue
                // a second formal task instead of silently discarding the
                // proof attempt because the primary request was numeric.
                if (task.request == "numeric" && role == "DEMONSTRATOR" && !task.lean_code.empty()) {
                    tasks.push_back(task);
                    task.id += "-lean";
                    task.request = "lean";
                }
                tasks.push_back(std::move(task));
            }
        } catch (...) {
            // Invalid model output remains an artifact but is not a verification task.
        }
    }
    return tasks;
}

std::string runTopic(const fs::path& run_directory) {
    try {
        const auto manifest = software_json::parse(readText(run_directory / "manifest.json"));
        const std::string topic = optionalString(manifest, "topic");
        if (!topic.empty()) return topic;
    } catch (...) { }
    // During a sequential run the final manifest does not exist yet.  This
    // context file gives interim verification the same domain guard as the
    // final pass, so a bad early candidate cannot become LOCKED_CANDIDATE.
    const fs::path context = run_directory / "research_topic.txt";
    return fs::is_regular_file(context) ? readText(context) : std::string{};
}

bool containsCaseInsensitive(const std::string& text, const std::string& needle) {
    return std::search(text.begin(), text.end(), needle.begin(), needle.end(),
                       [](char left, char right) { return std::tolower(static_cast<unsigned char>(left)) == std::tolower(static_cast<unsigned char>(right)); }) != text.end();
}

bool numericEncodingMatchesStatement(const Task& task) {
    // A numerical identity must not silently replace a claimed finite sum by a
    // tautology such as x^2=x^2. This is a structural guard, not a proof test.
    // Natural-language wording such as "the segment sum is 8" is not a
    // finite-sum assertion.  Only the actual supported sum notation needs a
    // matching sum expression.
    const bool statement_has_sum = containsCaseInsensitive(task.statement, "sum_{i=") ||
                                   containsCaseInsensitive(task.statement, "Σ");
    const bool expression_has_sum = containsCaseInsensitive(task.numeric_lhs, "sum") ||
                                    containsCaseInsensitive(task.numeric_rhs, "sum");
    return !statement_has_sum || expression_has_sum;
}

bool numericExpressionSupported(const std::string& expression) {
    // NumericEvaluator deliberately supports a small grammar (x, y, n, i,
    // sqrt, and one explicit finite sum).  Reject notation it cannot model
    // rather than letting a partial parse turn a multivariate or nested sum
    // into a misleading numerical survivor.
    size_t first_sum = expression.find("sum_{");
    if (first_sum != std::string::npos && expression.find("sum_{", first_sum + 1) != std::string::npos) return false;
    if (expression.find("x_") != std::string::npos || expression.find("y_") != std::string::npos ||
        expression.find("z_") != std::string::npos || expression.find("j") != std::string::npos ||
        expression.find("J") != std::string::npos || expression.find("k") != std::string::npos ||
        expression.find("K") != std::string::npos || expression.find("z") != std::string::npos || expression.find("Z") != std::string::npos)
        return false;
    for (size_t index = 0; index < expression.size();) {
        if (!std::isalpha(static_cast<unsigned char>(expression[index]))) { ++index; continue; }
        const size_t begin = index;
        while (index < expression.size() && std::isalpha(static_cast<unsigned char>(expression[index]))) ++index;
        std::string token = expression.substr(begin, index - begin);
        for (char& ch : token) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (token != "x" && token != "y" && token != "n" && token != "i" && token != "sum" && token != "sqrt") return false;
    }
    return true;
}

std::string compactForClaimMatch(std::string value) {
    value.erase(std::remove_if(value.begin(), value.end(), [](unsigned char ch) { return std::isspace(ch) != 0; }), value.end());
    return value;
}

bool leanMatchesNumericClaim(const Task& task) {
    // A dual numeric/Lean submission must prove the same equation that was
    // numerically tested.  This conservative lexical guard is intentional:
    // if a Lean encoding uses a different representation (for example a
    // Finset translation), the agent must submit it as a separate, explicit
    // formal candidate rather than letting an unrelated theorem upgrade this
    // object by accident.
    // Lean-only source tasks deliberately carry blank fields; some local
    // models spell that protocol value as "none".  It is not a numerical
    // claim and must not be rejected as though the literal Lean source had to
    // contain the word "none".  A real numeric/Lean dual submission still
    // receives the strict lexical binding below.
    const auto no_numeric_claim = [](const std::string& value) {
        return value.empty() || value == "none" || value == "NONE";
    };
    if (no_numeric_claim(task.numeric_lhs) || no_numeric_claim(task.numeric_rhs)) return true;
    const std::string code = compactForClaimMatch(task.lean_code);
    return code.find(compactForClaimMatch(task.numeric_lhs)) != std::string::npos &&
           code.find(compactForClaimMatch(task.numeric_rhs)) != std::string::npos;
}

bool isProperTimeTopic(const std::string& topic) {
    return containsCaseInsensitive(topic, "eigenzeit") || containsCaseInsensitive(topic, "proper time") ||
           containsCaseInsensitive(topic, "zeitdifferenz") || containsCaseInsensitive(topic, "uhrendifferenz") ||
           containsCaseInsensitive(topic, "ideale uhren");
}

bool properTimeEncodingMatchesTestCase(const Task& task) {
    // The test case is deliberately specified in the research prompt.  A
    // candidate for it must retain both dimensionless speed factors and the
    // Minkowski square-root factor; otherwise an ordinary elapsed-time sum can
    // masquerade as a proper-time calculation.
    const std::string encoding = task.numeric_lhs + " " + task.numeric_rhs;
    return containsCaseInsensitive(encoding, "sqrt(") && encoding.find("1-") != std::string::npos;
}

bool isMeanVelocityCounterhypothesis(const Task& task, const std::string& topic) {
    if (task.role != "FALSIFICATOR" || !isProperTimeTopic(topic)) return false;
    return containsCaseInsensitive(task.statement, "shortcut") || containsCaseInsensitive(task.statement, "mean") ||
           containsCaseInsensitive(task.statement, "equal total") || containsCaseInsensitive(task.statement, "same total") ||
           containsCaseInsensitive(task.statement, "gesamtdauer");
}

} // namespace

VerificationRunSummary verifyAxiomaRun(const fs::path& run_directory, const fs::path& lean_executable) {
    check(fs::is_directory(run_directory), "Axioma run directory does not exist: " + utf8(run_directory));
    const std::vector<Task> tasks = collectTasks(run_directory);
    const std::string topic = runTopic(run_directory);
    const fs::path proof_dir = run_directory / "lean_verification";
    fs::create_directories(proof_dir);
    Verifier verifier(lean_executable);
    NumericEvaluator numeric;
    VerificationRunSummary summary;
    summary.queued = static_cast<int>(tasks.size());
    summary.report_path = run_directory / "verification_report.json";
    std::ostringstream report;
    report << "{\n  \"format\": \"mre-axioma-verification-v1\",\n  \"results\": [\n";
    for (size_t i = 0; i < tasks.size(); ++i) {
        const Task& task = tasks[i];
        std::string status = task.request == "numeric" ? "NO_NUMERIC_EXPRESSION" : "NO_LEAN_CODE";
        std::string detail;
        std::string counterexample;
        std::string observation;
        std::string scope = "candidate";
        int points_tested = 0;
        if (task.request == "numeric" && (!numericExpressionSupported(task.numeric_lhs) || !numericExpressionSupported(task.numeric_rhs))) {
            status = "NUMERIC_ENCODING_UNSUPPORTED";
            detail = "Numeric expression uses notation outside Math_re's executable numeric grammar";
        } else if (task.request == "numeric" && isProperTimeTopic(topic) && !properTimeEncodingMatchesTestCase(task)) {
            status = "NUMERIC_ENCODING_MISMATCH";
            detail = "Proper-time test requires sqrt(1-(v/c)^2) and both signed 0.6 speed ratios";
        } else if (task.request == "numeric" && !task.numeric_lhs.empty() && !task.numeric_rhs.empty() && !numericEncodingMatchesStatement(task)) {
            status = "NUMERIC_ENCODING_MISMATCH";
            detail = "Numeric expressions do not encode the finite-sum structure asserted in the statement";
        } else if (task.request == "numeric" && !task.numeric_lhs.empty() && !task.numeric_rhs.empty()) {
            const bool natural_domain = containsCaseInsensitive(task.domain, "natural") || task.domain.find("ℕ") != std::string::npos;
            const auto result = numeric.testHypothesis(task.numeric_lhs, task.numeric_rhs, static_cast<uint64_t>(i + 1), natural_domain);
            status = numericVerdictToString(result.verdict);
            detail = result.details;
            counterexample = result.counterexample_point;
            observation = result.first_observation;
            points_tested = result.points_tested;
            if (status == "NUMERIC_COUNTEREXAMPLE" && isMeanVelocityCounterhypothesis(task, topic)) scope = "counterhypothesis";
        }
        if (task.request == "lean" && task.role != "DEMONSTRATOR") {
            status = "ROLE_POLICY_REJECTED";
            detail = "Only DEMONSTRATOR may submit Lean code for formal verification";
        } else if (task.request == "lean" && !leanMatchesNumericClaim(task)) {
            status = "LEAN_CLAIM_MISMATCH";
            detail = "Lean source does not contain the submitted numeric equality";
        } else if (task.request == "lean" && !task.lean_code.empty()) {
            ++summary.lean_attempted;
            const auto result = verifier.verifyCandidate(proof_dir, static_cast<int64_t>(i + 1), task.lean_code);
            status = verificationStatusToString(result.status);
            detail = result.error_message;
            if (result.status == VerificationStatus::FormallyProven) ++summary.formally_proven;
        }
        report << "    {\"role\":\"" << jsonEscape(task.role) << "\",\"artifact\":\"" << jsonEscape(task.artifact)
               << "\",\"origin\":\"" << jsonEscape(task.origin)
               << "\",\"math_re_candidate_id\":\"" << jsonEscape(task.math_re_candidate_id)
               << "\",\"id\":\"" << jsonEscape(task.id)
               << "\",\"statement\":\"" << jsonEscape(task.statement) << "\",\"domain\":\""
               << jsonEscape(task.domain) << "\",\"requested\":\"" << jsonEscape(task.request)
               << "\",\"status\":\"" << jsonEscape(status) << "\",\"detail\":\"" << jsonEscape(detail)
               << "\",\"counterexample\":\"" << jsonEscape(counterexample) << "\",\"numeric_observation\":\"" << jsonEscape(observation) << "\",\"scope\":\"" << scope
               << "\",\"points_tested\":" << points_tested << "}";
        if (i + 1 < tasks.size()) report << ',';
        report << '\n';
    }
    report << "  ],\n  \"scientific_rule\": \"Only FORMALLY_PROVEN entries are Lean-verified. All other entries remain unproven.\"\n}\n";
    writeText(summary.report_path, report.str());
    return summary;
}

int verificationBridgeSelftest(const fs::path& output_root) {
    check(!output_root.empty(), "Axioma verification selftest output root is required");
    const fs::path run_dir = output_root / "axioma-verification-selftest";
    fs::create_directories(run_dir);
    writeText(run_dir / "research_topic.txt", "Compute the Eigenzeit difference for v_1/c=+0.6 and v_2/c=-0.6.");
    writeText(run_dir / "EXPLORATOR.json",
              "{\"role\":\"EXPLORATOR\",\"status\":\"proposal\",\"objects\":[{\"id\":\"proper-time\",\"statement\":\"10-(5*sqrt(1-0.6^2)+5*sqrt(1-(-0.6)^2))=2\",\"domain\":\"time\",\"verification_request\":\"numeric\",\"numeric_lhs\":\"10-(5*sqrt(1-0.6^2)+5*sqrt(1-(-0.6)^2))\",\"numeric_rhs\":\"2\"},{\"id\":\"numeric-1\",\"statement\":\"x+x=2*x\",\"domain\":\"integers\",\"verification_request\":\"numeric\",\"numeric_lhs\":\"x+x\",\"numeric_rhs\":\"2*x\"},{\"id\":\"numeric-n\",\"statement\":\"n+n=2*n\",\"domain\":\"integers\",\"verification_request\":\"numeric\",\"numeric_lhs\":\"n+n\",\"numeric_rhs\":\"2*n\"},{\"id\":\"odd-sum\",\"statement\":\"sum of first n odd numbers is n^2\",\"domain\":\"natural n\",\"verification_request\":\"numeric\",\"numeric_lhs\":\"sum_{i=1}^n(2i-1)\",\"numeric_rhs\":\"n^2\"},{\"id\":\"nested-sum\",\"statement\":\"nested sum\",\"domain\":\"integers\",\"verification_request\":\"numeric\",\"numeric_lhs\":\"sum_{i=1}^n sum_{j=1}^n x_i\",\"numeric_rhs\":\"0\"}]}");
    writeText(run_dir / "DEMONSTRATOR.json",
              "{\"role\":\"DEMONSTRATOR\",\"status\":\"proof_sketch\",\"objects\":[{\"id\":\"lean-1\",\"statement\":\"1=1\",\"domain\":\"Nat\",\"verification_request\":\"lean\",\"lean_code\":\"theorem axioma_bridge_regression : (1 : Nat) = 1 := rfl\"},{\"id\":\"lean-comment\",\"statement\":\"2=2\",\"domain\":\"Nat\",\"verification_request\":\"lean\",\"lean_code\":\"-- a comment is not a theorem\"},{\"id\":\"lean-none\",\"statement\":\"1=1\",\"domain\":\"Nat\",\"verification_request\":\"lean\",\"numeric_lhs\":\"none\",\"numeric_rhs\":\"none\",\"lean_code\":\"theorem axioma_bridge_none_sentinel : (1 : Nat) = 1 := rfl\"},{\"id\":\"mismatched-proof\",\"statement\":\"x+x=2*x\",\"domain\":\"Nat\",\"verification_request\":\"numeric\",\"numeric_lhs\":\"x+x\",\"numeric_rhs\":\"2*x\",\"lean_code\":\"theorem unrelated : (1 : Nat) = 1 := rfl\"}]}");
    writeText(run_dir / "FALSIFICATOR.rejected.json",
              "{\"role\":\"FALSIFICATOR\",\"status\":\"counterexample\",\"objects\":[{\"id\":\"must-not-run\",\"statement\":\"1=0\",\"domain\":\"Nat\",\"verification_request\":\"numeric\",\"numeric_lhs\":\"1\",\"numeric_rhs\":\"0\"}]}");
    const VerificationRunSummary summary = verifyAxiomaRun(run_dir, {});
    check(summary.queued == 10, "Axioma verification selftest queued an unexpected task count");
    check(summary.lean_attempted == 3,
          "Axioma verification selftest did not send the known Lean candidate through the bridge");
    const std::string report = readText(summary.report_path);
    check(report.find("NUMERIC_SURVIVED") != std::string::npos && report.find("proper-time") != std::string::npos &&
          report.find("NUMERIC_ENCODING_UNSUPPORTED") != std::string::npos &&
          report.find("LEAN_CLAIM_MISMATCH") != std::string::npos &&
          report.find("Lean file elaborated but declares no theorem or lemma") != std::string::npos &&
          (report.find("FORMALLY_PROVEN") != std::string::npos || report.find("INFRASTRUCTURE_ERROR") != std::string::npos ||
           report.find("ELABORATION_FAILED") != std::string::npos),
          "Axioma verification selftest report lacks the numeric or Lean-path result");
    const size_t sentinel = report.find("\"id\":\"lean-none\"");
    check(sentinel != std::string::npos && report.substr(sentinel, 500).find("LEAN_CLAIM_MISMATCH") == std::string::npos,
          "Axioma verification selftest treated Lean-only sentinel fields as a numeric claim");
    return 0;
}

} // namespace mre::axioma
