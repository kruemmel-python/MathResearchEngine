#include "axioma_memory.hpp"
#include "software_json.hpp"

#include <set>

namespace mre::axioma {

namespace {

std::string lowerAscii(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return text;
}

std::set<std::string> topicWords(const std::string& text) {
    std::set<std::string> words;
    std::string word;
    for (const unsigned char ch : lowerAscii(text)) {
        if (std::isalnum(ch)) word.push_back(static_cast<char>(ch));
        else {
            if (word.size() >= 4) words.insert(word);
            word.clear();
        }
    }
    if (word.size() >= 4) words.insert(word);
    return words;
}

bool topicRelated(const std::string& current, const std::string& previous) {
    const auto left = topicWords(current);
    const auto right = topicWords(previous);
    int common = 0;
    for (const auto& word : left) if (right.count(word)) ++common;
    return common >= (left.size() >= 3 && right.size() >= 3 ? 2 : 1);
}

std::string readOptional(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return {};
    std::ostringstream content;
    content << input.rdbuf();
    return content.str();
}

void writeText(const fs::path& path, const std::string& content) {
    std::ofstream output(path, std::ios::binary);
    check(static_cast<bool>(output), "Cannot write Axioma memory artifact: " + utf8(path));
    output << content;
    check(static_cast<bool>(output), "Cannot finish Axioma memory artifact: " + utf8(path));
}

std::string clipped(std::string text, size_t max_size) {
    if (text.size() > max_size) text.resize(max_size);
    return text;
}

std::string compactArtifact(const std::string& role, const std::string& raw) {
    try {
        const auto root = software_json::parse(raw);
        const auto& objects = root.at("objects");
        if (objects.kind != software_json::Value::Kind::array_value || objects.array.empty()) return {};
        const auto& object = objects.array.front();
        return "role=" + role + "; source=" + root.at("math_re_candidate_id").str() +
               "; status=" + root.at("status").str() + "; summary=" + clipped(root.at("summary").str(), 360) +
               "; statement=" + clipped(object.at("statement").str(), 600);
    } catch (...) {
        return {};
    }
}

} // namespace

AxiomaMemory::AxiomaMemory(const fs::path& database_path) : db_(database_path), output_root_(database_path.parent_path()) {
    db_.exec("CREATE TABLE IF NOT EXISTS axioma_runs ("
             "run_id TEXT PRIMARY KEY, created_at TEXT NOT NULL, topic TEXT NOT NULL, endpoint TEXT NOT NULL, "
             "completed_roles INTEGER NOT NULL, all_structured INTEGER NOT NULL);");
    db_.exec("CREATE TABLE IF NOT EXISTS axioma_artifacts ("
             "id INTEGER PRIMARY KEY AUTOINCREMENT, run_id TEXT NOT NULL, role TEXT NOT NULL, artifact_path TEXT NOT NULL, "
             "raw_json TEXT NOT NULL, service_ok INTEGER NOT NULL, structured INTEGER NOT NULL, backend TEXT NOT NULL, elapsed_ms INTEGER NOT NULL, "
             "FOREIGN KEY(run_id) REFERENCES axioma_runs(run_id));");
    db_.exec("CREATE INDEX IF NOT EXISTS idx_axioma_artifacts_run ON axioma_artifacts(run_id);");
}

void AxiomaMemory::storeRun(const std::string& run_id, const std::string& topic, const std::string& endpoint,
                            int completed_roles, bool all_structured,
                            const std::vector<AxiomaArtifactRecord>& artifacts) {
    check(!run_id.empty(), "Axioma memory requires a run id");
    db_.beginTransaction();
    try {
        Stmt existing(db_, "SELECT COUNT(*) FROM axioma_runs WHERE run_id = ?;");
        existing.bind(1, run_id);
        check(existing.step() && existing.getInt64(0) == 0, "Axioma run id already exists: " + run_id);
        Stmt insertRun(db_, "INSERT INTO axioma_runs(run_id,created_at,topic,endpoint,completed_roles,all_structured) VALUES(?,?,?,?,?,?);");
        insertRun.bind(1, run_id);
        insertRun.bind(2, currentTimestamp());
        insertRun.bind(3, topic);
        insertRun.bind(4, endpoint);
        insertRun.bind(5, completed_roles);
        insertRun.bind(6, all_structured ? 1 : 0);
        check(!insertRun.step(), "Axioma run insertion unexpectedly returned a row");
        Stmt insertArtifact(db_, "INSERT INTO axioma_artifacts(run_id,role,artifact_path,raw_json,service_ok,structured,backend,elapsed_ms) VALUES(?,?,?,?,?,?,?,?);");
        for (const auto& artifact : artifacts) {
            insertArtifact.bind(1, run_id);
            insertArtifact.bind(2, artifact.role);
            insertArtifact.bind(3, artifact.artifact_path);
            insertArtifact.bind(4, artifact.raw_json);
            insertArtifact.bind(5, artifact.service_ok ? 1 : 0);
            insertArtifact.bind(6, artifact.structured ? 1 : 0);
            insertArtifact.bind(7, artifact.backend);
            insertArtifact.bind(8, artifact.elapsed_ms);
            check(!insertArtifact.step(), "Axioma artifact insertion unexpectedly returned a row");
            insertArtifact.reset();
        }
        db_.commit();
    } catch (...) {
        db_.rollback();
        throw;
    }
}

int64_t AxiomaMemory::runCount() { return db_.count("SELECT COUNT(*) FROM axioma_runs;"); }
int64_t AxiomaMemory::artifactCount() { return db_.count("SELECT COUNT(*) FROM axioma_artifacts;"); }

std::string AxiomaMemory::recallForTopic(const std::string& topic, size_t max_runs) {
    if (topic.empty() || max_runs == 0) return {};
    std::ostringstream handoff;
    size_t accepted_runs = 0;
    try {
        Stmt runs(db_, "SELECT run_id,topic FROM axioma_runs ORDER BY created_at DESC LIMIT 32;");
        while (runs.step() && accepted_runs < max_runs) {
            const std::string run_id = runs.getText(0);
            const std::string old_topic = runs.getText(1);
            if (!topicRelated(topic, old_topic)) continue;
            std::vector<std::string> artifacts;
            Stmt entries(db_, "SELECT role,raw_json FROM axioma_artifacts WHERE run_id=? AND structured=1 ORDER BY id ASC LIMIT 4;");
            entries.bind(1, run_id);
            while (entries.step()) {
                const std::string compact = compactArtifact(entries.getText(0), entries.getText(1));
                if (!compact.empty()) artifacts.push_back(compact);
            }
            const std::string verification = clipped(readOptional(output_root_ / run_id / "verification_report.json"), 1800);
            if (artifacts.empty() && verification.empty()) continue;
            handoff << "\n--- PRIOR AXIOMA RUN (untrusted proposals; verifier report is authoritative) ---\n"
                    << "run=" << run_id << "\ntopic=" << clipped(old_topic, 360) << '\n';
            for (const auto& artifact : artifacts) handoff << artifact << '\n';
            if (!verification.empty()) handoff << "VERIFIER_REPORT:\n" << verification << '\n';
            ++accepted_runs;
        }
    } catch (...) {
        // Persistent memory may be absent or from an older incomplete run.
        // It must never prevent a fresh research run.
        return {};
    }
    return clipped(handoff.str(), 5000);
}

int axiomaMemorySelftest(const fs::path& output_root) {
    check(!output_root.empty(), "Axioma memory selftest output root is required");
    fs::create_directories(output_root);
    AxiomaMemory memory(output_root / "axioma_memory_selftest.sqlite");
    const std::string id = "memory-selftest-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    fs::create_directories(output_root / id);
    writeText(output_root / id / "verification_report.json",
              "{\"results\":[{\"status\":\"NUMERIC_SURVIVED\",\"id\":\"memory-test\"}]}");
    memory.storeRun(id, "Affine cancellation research selftest", "http://127.0.0.1:9381", 1, true,
                    {{"EXPLORATOR", "EXPLORATOR.json",
                      "{\"role\":\"EXPLORATOR\",\"status\":\"proposal\",\"summary\":\"memory summary\",\"research_kind\":\"derived_variant\",\"parent_statement\":\"\",\"math_re_candidate_id\":\"source-0\",\"objects\":[{\"id\":\"memory-test\",\"statement\":\"derived relation\",\"domain\":\"test\",\"assumptions\":[],\"verification_request\":\"none\",\"numeric_lhs\":\"\",\"numeric_rhs\":\"\",\"lean_code\":\"\"}]}", true, true, "cpu", 1}});
    check(memory.runCount() >= 1 && memory.artifactCount() >= 1, "Axioma memory did not persist the selftest artifact");
    const std::string recalled = memory.recallForTopic("Affine cancellation follow-up", 1);
    check(recalled.find("memory summary") != std::string::npos && recalled.find("NUMERIC_SURVIVED") != std::string::npos,
          "Axioma memory did not return verifier-linked research context");
    return 0;
}

} // namespace mre::axioma
