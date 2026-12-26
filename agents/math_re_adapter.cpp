#include "math_re_adapter.hpp"

#include "litert_backend.hpp"
#include "database.hpp"
#include "generator.hpp"
#include "hypothesis_evolution.hpp"
#include "numeric_evaluator.hpp"
#include "type_graph.hpp"
#include "experiment_runner.hpp"
#include "verifier.hpp"

namespace mre::axioma {
namespace {

void writeText(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    check(static_cast<bool>(out), "Cannot write Math_re evidence: " + utf8(path));
    out << text;
    check(static_cast<bool>(out), "Cannot finish Math_re evidence: " + utf8(path));
}

std::string clipped(std::string value, size_t limit = 5600) {
    if (value.size() > limit) value.resize(limit);
    return value;
}

std::string leanModuleForSource(std::string source_file) {
    for (char& ch : source_file) if (ch == '\\' || ch == '/') ch = '.';
    if (source_file.size() > 5 && source_file.substr(source_file.size() - 5) == ".lean") source_file.resize(source_file.size() - 5);
    return source_file;
}

std::string declarationExcerpt(const fs::path& lean_root, const std::string& source_file, int source_line) {
    const fs::path path = lean_root / fs::path(source_file);
    std::ifstream input(path, std::ios::binary);
    if (!input || source_line <= 0) return {};
    std::string line;
    for (int line_number = 1; line_number < source_line && std::getline(input, line); ++line_number) {}
    std::ostringstream excerpt;
    while (std::getline(input, line)) {
        if (!excerpt.str().empty()) excerpt << '\n';
        excerpt << line;
        const std::string current = excerpt.str();
        if (current.find(":=") != std::string::npos || current.size() >= 1800) return clipped(current, 1800);
    }
    return clipped(excerpt.str(), 1800);
}

std::string formalizationScaffold(const std::string& declaration_name, const std::string& source_file) {
    // A verified source-guided transformation library.  These are explicit
    // corollary construction rules, not assertions about arbitrary pairs of
    // declarations.  The first entry exercises a real Math_re theorem with a
    // general observation/transport operator.
    if (declaration_name == "iterate_algebraMap" &&
        leanModuleForSource(source_file) == "OAI.Algebra.AffineCancellation.FractionDerivation") {
        return R"lean(import OAI.Algebra.AffineCancellation.FractionDerivation
namespace OAI
noncomputable section
namespace ComplexCancellation.FractionDerivation
variable {k R K : Type*} [CommRing k] [CommRing R] [Field K]
  [Algebra k R] [Algebra R K] [IsFractionRing R K] [Algebra k K] [IsScalarTower k R K]
theorem axioma_iterate_algebraMap_congr
    {M : Sort*} (F : K -> M) (D : Derivation k R R) (r : R) (n : Nat) :
    F ((extend D : K -> K)^[n] (algebraMap R K r)) =
      F (algebraMap R K ((D : R -> R)^[n] r)) := by
  exact congrArg F (iterate_algebraMap D r n)
end ComplexCancellation.FractionDerivation
end
end OAI)lean";
    }
    if (declaration_name == "chart_inclusion" &&
        leanModuleForSource(source_file) == "OAI.Algebra.AffineCancellation.Bundle") {
        // This is a source-derived pointwise corollary, not a restatement:
        // the source theorem is an equality of algebra homomorphisms, while
        // the candidate transports it to every element of Quadric.R.
        return R"lean(import OAI.Algebra.AffineCancellation.Bundle
namespace OAI
noncomputable section
namespace ComplexCancellation.Bundle
theorem axioma_chart_inclusion_apply (r : Quadric.R) :
    chart (inclusion r) = ι r := by
  exact DFunLike.congr_fun chart_inclusion r
end ComplexCancellation.Bundle
end
end OAI)lean";
    }
    if (declaration_name == "inclusion_injective" &&
        leanModuleForSource(source_file) == "OAI.Algebra.AffineCancellation.Bundle") {
        // An injectivity witness is operationally useful only once AXIOMA
        // turns it into the corresponding cancellation rule.  This is a
        // distinct proposition with an explicit premise, and Lean checks the
        // transformation against the source lemma.
        return R"lean(import OAI.Algebra.AffineCancellation.Bundle
namespace OAI
noncomputable section
namespace ComplexCancellation.Bundle
theorem axioma_inclusion_cancel (x y : Quadric.R)
    (h : inclusion x = inclusion y) : x = y := by
  exact inclusion_injective h
end ComplexCancellation.Bundle
end
end OAI)lean";
    }
    return {};
}

std::string derivedCorollaryStatement(const std::string& declaration_name, const std::string& source_file) {
    const std::string module = leanModuleForSource(source_file);
    if (declaration_name == "iterate_algebraMap" && module == "OAI.Algebra.AffineCancellation.FractionDerivation")
        return "iterate_algebraMap transport corollary: for every F, F((extend D)^[n](algebraMap R K r)) = F(algebraMap R K ((D)^[n] r)).";
    if (declaration_name == "chart_inclusion" && module == "OAI.Algebra.AffineCancellation.Bundle")
        return "chart_inclusion pointwise corollary: for every r, chart(inclusion r) = iota r.";
    if (declaration_name == "inclusion_injective" && module == "OAI.Algebra.AffineCancellation.Bundle")
        return "inclusion_injective cancellation corollary: inclusion x = inclusion y implies x = y.";
    return {};
}

std::string lowerAscii(std::string value) {
    for (char& ch : value) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return value;
}

std::vector<std::string> topicTerms(const std::string& topic) {
    const std::string lower = lowerAscii(topic);
    if (lower.find("eigenzeit") != std::string::npos || lower.find("proper time") != std::string::npos ||
        lower.find("uhr") != std::string::npos || lower.find("zeit") != std::string::npos ||
        lower.find("geschwindigkeit") != std::string::npos)
        return {"velocity", "lorentz", "relativity", "spacetime"};
    if ((lower.find("ungerad") != std::string::npos || lower.find("odd") != std::string::npos) &&
        (lower.find("summe") != std::string::npos || lower.find("sum") != std::string::npos))
        return {"odd", "sum", "nat", "finite"};
    if (lower.find("summe") != std::string::npos || lower.find("sum_") != std::string::npos)
        return {"sum", "series", "finite"};
    // Map the user-facing German and English descriptions of the bundled
    // affine-cancellation development to the stable corpus vocabulary.  The
    // database stores Lean identifiers in English, so passing through words
    // such as "Kürzung" produced an empty agenda despite relevant sources.
    if (lower.find("affin") != std::string::npos || lower.find("kürz") != std::string::npos ||
        lower.find("kuerz") != std::string::npos || lower.find("cancellation") != std::string::npos ||
        lower.find("derivation") != std::string::npos || lower.find("bruch") != std::string::npos ||
        lower.find("fraction") != std::string::npos)
        return {"affine", "cancellation", "derivation"};
    if (lower.find("polynom") != std::string::npos) return {"polynomial", "polynom"};
    if (lower.find("matrix") != std::string::npos) return {"matrix", "linear"};
    std::istringstream words(lower);
    std::vector<std::string> terms;
    for (std::string word; words >> word;) {
        word.erase(std::remove_if(word.begin(), word.end(), [](unsigned char c) { return !std::isalnum(c); }), word.end());
        if (word.size() >= 6) terms.push_back(word);
        if (terms.size() == 3) break;
    }
    return terms;
}

bool isResearchCandidate(const Candidate& candidate) {
    // The source generator's DirectCheck is only f(x)=f(x).  Its bare
    // Equivalence branch can also pair unrelated propositions merely because
    // both are propositions.  Neither represents a mathematical development.
    // Retain only relations whose construction has an explicit structural
    // interpretation that the later team can examine and attempt to refute.
    const std::string& code = candidate.hypothesis_code;
    if (code.find("Relation: EndomorphismCommutation") != std::string::npos) return true;
    if (code.find("Relation: MorphismComposition") == std::string::npos) return false;
    // f (g x) = (f ∘ g) x is definitional unfolding, not a derived law.
    // The generator records it as a type-compatible composition check, but it
    // cannot provide a research hypothesis until an additional invariant is
    // present.  Keep it out of the team evidence entirely.
    return code.find(" ∘ ") == std::string::npos;
}

bool candidateBindsBothSources(const Candidate& candidate) {
    // A generator relation is meaningful only when both of its cited source
    // declarations occur in the proposed theorem itself.  Merely appending a
    // second name as a #check line previously made unrelated "kernel = 0"
    // assertions look like a two-source hypothesis.
    const size_t theorem = candidate.hypothesis_code.find("theorem ");
    const size_t proof = candidate.hypothesis_code.find(":= by", theorem);
    if (theorem == std::string::npos || proof == std::string::npos ||
        candidate.source_a.empty() || candidate.source_b.empty()) return false;
    const std::string goal = candidate.hypothesis_code.substr(theorem, proof - theorem);
    return goal.find(candidate.source_a) != std::string::npos &&
           goal.find(candidate.source_b) != std::string::npos;
}

bool candidateMatchesTopic(const Candidate& candidate, const std::vector<std::string>& terms) {
    if (terms.empty()) return false;
    const std::string searchable = lowerAscii(candidate.source_a + " " + candidate.source_b + " " +
                                              candidate.file_a + " " + candidate.file_b + " " +
                                              candidate.type_sig_a + " " + candidate.type_sig_b);
    int matches = 0;
    for (const auto& term : terms) if (searchable.find(term) != std::string::npos) ++matches;
    return matches >= (terms.size() > 1 ? 2 : 1);
}

Candidate candidateFromEvolution(const EvolvedHypothesis& evolved, uint64_t seed, int ordinal) {
    Candidate candidate;
    candidate.seed = seed;
    candidate.ordinal = ordinal;
    candidate.strategy = "topic_bound_evolution";
    candidate.mode = "TOPIC_BOUND";
    candidate.status = "GENERATED";
    candidate.source_a = evolved.root_a.name;
    candidate.source_b = evolved.root_b.name;
    candidate.file_a = evolved.root_a.file;
    candidate.file_b = evolved.root_b.file;
    candidate.type_sig_a = evolved.root_a.type_raw;
    candidate.type_sig_b = evolved.root_b.type_raw;
    candidate.details = "Hypothesis: " + hypothesisRelationToString(evolved.relation) +
                        " | topic-bound steps=" + std::to_string(evolved.evolution_steps) +
                        " | stability=" + std::to_string(evolved.stability_score) +
                        " | " + evolved.provenance;
    candidate.hypothesis_code = "-- MRE_EXPLORATORY_ONLY: topic-bound formal hypothesis generation\n" +
                                evolved.theorem_statement + "\n" + evolved.check_script;
    candidate.imports = evolved.imports;
    return candidate;
}

fs::path configuredLeanSourceRoot(const fs::path& source_database) {
    // The indexed declarations are not enough for Lean: the corresponding
    // compiled modules must be present as well.  The portable bundle can set
    // this explicitly, while a co-located lean_modules directory is a useful
    // zero-configuration convention.
    if (const char* value = std::getenv("MRE_MATH_RE_LEAN_ROOT"); value && *value) {
        const fs::path root = value;
        if (fs::is_directory(root)) return root;
    }
    const fs::path adjacent = source_database.parent_path() / "lean_modules";
    return fs::is_directory(adjacent) ? adjacent : fs::path{};
}

bool hasCompiledModuleForSource(const fs::path& root, const std::string& source_file) {
    if (root.empty() || source_file.empty()) return false;
    fs::path module = root / fs::path(source_file);
    module.replace_extension(".olean");
    return fs::is_regular_file(module);
}

bool hasAnyCompiledModule(const fs::path& root) {
    if (root.empty()) return false;
    std::error_code error;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, error), end;
         it != end; it.increment(error)) {
        if (!error && it->is_regular_file(error) && it->path().extension() == ".olean") return true;
        error.clear();
    }
    return false;
}

int countUsableSourceModules(Db& source, const fs::path& root) {
    if (root.empty()) return 0;
    // A portable bundle normally contains the Mathlib closure as well as a
    // small set of Math_re OLean modules.  Scan the latter first: Mathlib
    // artifacts prove only that Lean can start, whereas an OAI module joined
    // to a declaration in the source database proves that the discovery pool
    // is actually source-bound.
    const fs::path module_root = fs::is_directory(root / "OAI") ? root / "OAI" : root;
    Stmt exists(source, "SELECT 1 FROM declarations WHERE file=?1 LIMIT 1");
    std::set<std::string> matched;
    std::error_code error;
    for (fs::recursive_directory_iterator it(module_root, fs::directory_options::skip_permission_denied, error), end;
         it != end; it.increment(error)) {
        if (error || !it->is_regular_file(error) || it->path().extension() != ".olean") { error.clear(); continue; }
        fs::path relative = it->path().lexically_relative(root);
        relative.replace_extension(".lean");
        std::string source_file = relative.generic_string();
        std::replace(source_file.begin(), source_file.end(), '/', '\\');
        exists.bind(1, source_file);
        const bool found = exists.step();
        exists.reset();
        if (found) matched.insert(std::move(source_file));
    }
    return static_cast<int>(matched.size());
}

bool hasClosedLeanPackageSet(const fs::path& root) {
    if (root.empty()) return false;
    // A cached Mathlib OLean records declarations from its exact Batteries,
    // Aesop, Qq, and related package revisions.  A partial copy can look
    // importable by filename while failing later with an "unknown declaration"
    // during elaboration.  The closure synchronizer writes this receipt only
    // after the full package set has reached the bundle.
    const bool has_manifest = fs::is_regular_file(root / "mathlib_closure_manifest.json");
    // v2 preserves Lake's individual package roots and records them in
    // lean_path.txt. It is never safe to treat that layout as closed without
    // its receipt, even though Mathlib is no longer directly below root.
    if (fs::is_regular_file(root / "lean_path.txt")) return has_manifest;
    const bool contains_mathlib = fs::is_directory(root / "Mathlib");
    return !contains_mathlib || has_manifest;
}

std::string normalizeLeanPathEntry(std::string line) {
    if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
        static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF)
        line.erase(0, 3);
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
    size_t first = 0;
    while (first < line.size() && std::isspace(static_cast<unsigned char>(line[first]))) ++first;
    line.erase(0, first);
    return line;
}

void addLeanPath(const fs::path& root) {
    if (root.empty()) return;
    std::vector<fs::path> module_roots;
    const fs::path path_file = root / "lean_path.txt";
    std::ifstream configured_paths(path_file);
    for (std::string line; std::getline(configured_paths, line);) {
        line = normalizeLeanPathEntry(std::move(line));
        if (line.empty() || line[0] == '#') continue;
        const fs::path candidate = line == "." ? root : root / fs::path(line);
        if (fs::is_directory(candidate)) module_roots.push_back(candidate);
    }
    if (module_roots.empty()) module_roots.push_back(root);
    // Setting LEAN_PATH replaces Lean's implicit standard-library lookup.
    // Lake normally appends <sysroot>/lib/lean; AXIOMA invokes Lean directly,
    // so replicate that essential part of `lake env`.  Otherwise existing
    // OLeans can fail with misleading "failed to read ...Lean/...olean"
    // diagnostics even though the file itself is present.
    fs::path standard_library;
    if (const char* configured = std::getenv("MRE_AXIOMA_LEAN_EXE"); configured && *configured) {
        const fs::path executable = configured;
        standard_library = executable.parent_path().parent_path() / "lib" / "lean";
    }
    if (standard_library.empty() || !fs::is_directory(standard_library)) {
        if (const char* sysroot = std::getenv("LEAN_SYSROOT"); sysroot && *sysroot) {
            standard_library = fs::path(sysroot) / "lib" / "lean";
        }
    }
    const std::string standard_text = fs::is_directory(standard_library) ? utf8(standard_library) : "";
    // AXIOMA is portable by construction.  Never append an inherited
    // LEAN_PATH here: doing so could silently import OLeans from another
    // drive and make a result non-reproducible on the portable installation.
#ifdef _WIN32
    std::string updated;
    for (const auto& module_root : module_roots) {
        if (!updated.empty()) updated += ";";
        updated += utf8(module_root);
    }
    if (!standard_text.empty()) updated += ";" + standard_text;
    _putenv_s("LEAN_PATH", updated.c_str());
    _putenv_s("MRE_IMPORTABLE_ONLY", "1");
#else
    std::string updated;
    for (const auto& module_root : module_roots) {
        if (!updated.empty()) updated += ":";
        updated += utf8(module_root);
    }
    if (!standard_text.empty()) updated += ":" + standard_text;
    setenv("LEAN_PATH", updated.c_str(), 1);
#endif
}

std::string probeLeanEnvironment(const fs::path& run_directory, const std::string& module) {
    if (module.empty()) return "No importable Math_re module was available for the Lean probe";
    // A manifest and matching filenames are only a packaging claim.  Lean
    // must deserialize one representative Math_re import before AXIOMA can
    // offer any source task as formalization-ready.  Bound this diagnostic:
    // it is an environment check, never an unbounded proof search.
    Verifier verifier;
    uint32_t timeout_ms = 120000;
    if (const char* configured = std::getenv("MRE_AXIOMA_LEAN_PROBE_TIMEOUT_MS"); configured && *configured) {
        try { timeout_ms = static_cast<uint32_t>(std::stoul(configured)); } catch (...) { }
    }
    verifier.setTimeoutMs(timeout_ms);
    const std::string source = "import " + module + "\n" +
        "theorem axioma_environment_probe : True := True.intro\n";
    const auto result = verifier.verifyCandidate(run_directory / "lean_environment_probe", 0, source);
    if (result.status == VerificationStatus::FormallyProven) return {};
    std::string detail = verificationStatusToString(result.status) + ": " + result.error_message;
    if (!result.stdout_output.empty()) {
        std::string output = result.stdout_output;
        if (output.size() > 900) output.resize(900);
        detail += " | Lean output: " + output;
    }
    return detail;
}

} // namespace

MathReEvidence prepareMathReEvidence(const fs::path& source_database, const fs::path& run_directory,
                                     uint64_t seed, const std::string& topic) {
    // Kept in the public adapter contract for reproducible offline proposal
    // batches.  The interactive source-guided path intentionally does not
    // consume a random corpus-wide proposal pool.
    (void)seed;
    MathReEvidence evidence;
    evidence.configured = !source_database.empty();
    evidence.report_path = run_directory / "math_re_module_report.json";
    evidence.formal_worklist_path = run_directory / "math_re_formal_worklist.json";
    if (source_database.empty()) {
        writeText(evidence.report_path,
                  "{\"format\":\"mre-axioma-math-re-v1\",\"status\":\"NOT_CONFIGURED\","
                  "\"detail\":\"No Math_re source database was supplied.\"}\n");
        evidence.prompt_context = "Math_re specialist modules: no source database configured; do not claim corpus-derived discovery.";
        return evidence;
    }
    try {
        check(fs::is_regular_file(source_database), "Math_re source database does not exist: " + utf8(source_database));
        Db source(source_database, true);
        evidence.source_readable = true;
        const fs::path lean_root = configuredLeanSourceRoot(source_database);
        const bool closed_lean_packages = hasClosedLeanPackageSet(lean_root);
        std::set<std::string> topical_names;
        std::vector<std::string> topical_lines;
        const auto terms = topicTerms(topic);
        // Rank declarations by overlapping topic terms. A single lexical hit
        // (for example a file family named "Odd...") is weak evidence; with
        // several supplied terms, require at least two matches in declaration
        // name/signature before passing the item to the research team.
        struct RankedDeclaration {
            int score;
            std::string name;
            std::string source_file;
            int source_line;
            std::string signature;
            std::string line;
            SemanticDeclaration semantic;
        };
        std::vector<RankedDeclaration> topical_declarations;
        std::vector<RankedDeclaration> ranked;
        if (!terms.empty()) {
            std::ostringstream sql;
            sql << "SELECT file,line,kind,name,statement FROM declarations "
                   "WHERE kind IN ('theorem','lemma') "
                   "AND lower(statement) NOT LIKE 'private %' "
                   "AND lower(file) NOT LIKE '%certificate%' "
                   "AND length(statement) BETWEEN 20 AND 1400 AND (";
            const size_t required_terms = (std::min)(size_t{2}, terms.size());
            for (size_t i = 0; i < required_terms; ++i) {
                if (i) sql << " AND ";
                sql << "lower(file || ' ' || name || ' ' || statement) LIKE ?" << (i + 1);
            }
            sql << ") LIMIT 256";
            Stmt query(source, sql.str());
            for (size_t i = 0; i < required_terms; ++i) query.bind(static_cast<int>(i + 1), "%" + terms[i] + "%");
            while (query.step()) {
                const std::string source_file = query.getText(0);
                const std::string name = query.getText(3);
                const std::string signature = query.getText(4);
                const std::string lower_name = lowerAscii(name);
                const std::string searchable = lowerAscii(source_file + " " + name + " " + signature);
                int score = 0;
                int matched_terms = 0;
                for (size_t index = 0; index < terms.size(); ++index) {
                    const int specificity = index == 0 ? 4 : (index == 1 ? 3 : 1);
                    if (lower_name.find(terms[index]) != std::string::npos) {
                        score += 2 * specificity;
                        ++matched_terms;
                    } else if (searchable.find(terms[index]) != std::string::npos) {
                        score += specificity;
                        ++matched_terms;
                    }
                }
                if (matched_terms < (terms.size() > 1 ? 2 : 1)) continue;
                ranked.push_back({score, name, source_file, static_cast<int>(query.getInt64(1)), signature, source_file + ":" + std::to_string(query.getInt64(1)) + " " +
                    name + " [" + query.getText(2) + "] " + clipped(signature, 220),
                    extractSemanticFromRawStatement(source_file, query.getInt64(1), query.getText(2), name, signature)});
            }
        }
        std::stable_sort(ranked.begin(), ranked.end(), [](const RankedDeclaration& left, const RankedDeclaration& right) {
            return left.score > right.score;
        });
        // Keep a broader discovery dossier separate from the much narrower
        // Lean agenda.  Previously the importability test ran before ranking,
        // which hid nearly the entire 2.37M-declaration Math_re corpus from
        // the agents and made AXIOMA look as though Math_re had only a few
        // facts.  An unbundled declaration can inspire a candidate, but it
        // may never be presented as Lean-verifiable until its module is staged.
        std::vector<RankedDeclaration> discovery_declarations;
        for (const auto& item : ranked) {
            if (item.name.empty() || !topical_names.insert(item.name).second) continue;
            if (discovery_declarations.size() < 12) discovery_declarations.push_back(item);
            if ((topical_lines.size() < 3 || !formalizationScaffold(item.name, item.source_file).empty()) &&
                hasCompiledModuleForSource(lean_root, item.source_file)) {
                topical_lines.push_back(item.line);
                topical_declarations.push_back(item);
            }
        }
        Db discovery(run_directory / "math_re_candidates.sqlite");
        evidence.source_declarations = static_cast<int>(topical_lines.size());
        evidence.discovery_declarations = static_cast<int>(discovery_declarations.size());
        for (size_t i = 0; i < discovery_declarations.size(); ++i) {
            evidence.discovery_ids.push_back("discovery-" + std::to_string(i));
            evidence.discovery_declaration_names.push_back(discovery_declarations[i].name);
            if (!hasCompiledModuleForSource(lean_root, discovery_declarations[i].source_file))
                evidence.unstaged_discovery_ids.push_back("discovery-" + std::to_string(i));
        }
        evidence.importable_source_modules = countUsableSourceModules(source, lean_root);
        evidence.lean_environment_ready = closed_lean_packages && evidence.importable_source_modules > 0;
        // Math_re must contribute constructions, not just citations.  Unlike
        // a free-form idea list, a formal work item must originate in a module
        // that this AXIOMA installation can actually import.  Otherwise the
        // DEMONSTRATOR would receive an impossible Lean task and a later
        // compiler failure would teach the team nothing about the hypothesis.
        if (evidence.lean_environment_ready) {
            addLeanPath(lean_root);
            if (!topical_declarations.empty()) {
                evidence.lean_environment_probe_attempted = true;
                evidence.lean_environment_probe_detail = probeLeanEnvironment(
                    run_directory, leanModuleForSource(topical_declarations.front().source_file));
                evidence.lean_environment_ready = evidence.lean_environment_probe_detail.empty();
            }
        }
        else _putenv_s("MRE_IMPORTABLE_ONLY", "");
        // Build proposals directly from the ranked topic pool.  A previous
        // implementation sampled 24 declarations from the whole corpus and
        // filtered *after* evolution; at 2.37M declarations that routinely
        // yielded no topic-related proposal.  Here Math_re's native evolution
        // engine sees only source declarations that passed the topic ranker.
        // It remains a hypothesis generator, not a proof oracle.
        TypeGraph native_graph;
        HypothesisGenerator native_generator(native_graph);
        std::vector<Candidate> proposals;
        try {
            std::vector<SemanticDeclaration> topic_pool;
            for (const auto& item : discovery_declarations) {
                if (!item.semantic.name.empty()) topic_pool.push_back(item.semantic);
            }
            for (size_t left = 0; left < topic_pool.size() && proposals.size() < 4; ++left) {
                for (size_t right = left + 1; right < topic_pool.size() && proposals.size() < 4; ++right) {
                    const auto evolved = HypothesisEvolutionEngine::evolve(
                        topic_pool, left, right, seed + static_cast<uint64_t>(left * 131 + right), 12, false);
                    Candidate candidate = candidateFromEvolution(evolved, seed, static_cast<int>(proposals.size()));
                    if (!isResearchCandidate(candidate) || !candidateBindsBothSources(candidate) ||
                        !candidateMatchesTopic(candidate, terms)) continue;
                    proposals.push_back(std::move(candidate));
                }
            }
            if (!proposals.empty()) native_generator.saveCandidates(discovery, proposals);
        } catch (const std::exception& error) {
            evidence.proposal_error = error.what();
        }
        evidence.proposed = static_cast<int>(proposals.size());
        for (size_t i = 0; i < proposals.size(); ++i) {
            evidence.structural_proposal_ids.push_back("proposal-" + std::to_string(i));
            std::vector<std::string> sources;
            if (!proposals[i].source_a.empty()) sources.push_back(proposals[i].source_a);
            if (!proposals[i].source_b.empty() && proposals[i].source_b != proposals[i].source_a)
                sources.push_back(proposals[i].source_b);
            evidence.structural_proposal_source_names.push_back(std::move(sources));
            std::string formal_source_id;
            for (size_t declaration_index = 0; declaration_index < topical_declarations.size(); ++declaration_index) {
                if (proposals[i].source_a == topical_declarations[declaration_index].name ||
                    proposals[i].source_b == topical_declarations[declaration_index].name) {
                    formal_source_id = "source-" + std::to_string(declaration_index);
                    break;
                }
            }
            evidence.structural_proposal_formal_source_ids.push_back(std::move(formal_source_id));
        }
        std::vector<Candidate> candidates;
        int generated_pool_count = 0;
        // Do not compile a shotgun portfolio of speculative declarations here.
        // It both consumes memory and makes a theorem-shaped template appear
        // more meaningful than it is.  The team must first turn one
        // source-guided work item into an explicit, falsifiable candidate;
        // only that candidate is placed on the Lean queue by the verifier.
        // The isolated candidate database remains present for later audited
        // agent refinements, but starts empty by design.
        evidence.generated = static_cast<int>(candidates.size());
        // A structural proposal is useful to the team only if it can be
        // traced back to the exact source declarations and Lean modules that
        // motivated it.  Persist this contract independently of the prompt:
        // the roles may refine it, but cannot later claim an unrelated proof.
        std::ostringstream worklist;
        worklist << "{\n  \"format\": \"mre-axioma-formal-worklist-v1\",\n  \"items\": [\n";
        for (size_t i = 0; i < topical_declarations.size(); ++i) {
            const auto& declaration = topical_declarations[i];
            const std::string source_id = "source-" + std::to_string(i);
            const std::string scaffold = formalizationScaffold(declaration.name, declaration.source_file);
            const std::string derived_statement = derivedCorollaryStatement(declaration.name, declaration.source_file);
            evidence.source_agenda_ids.push_back(source_id);
            evidence.source_agenda_declaration_names.push_back(declaration.name);
            evidence.source_agenda_derived_statements.push_back(derived_statement);
            worklist << "    {\"id\":\"" << source_id << "\",\"status\":\"PENDING_AGENT_FORMALIZATION\",\"strategy\":\"source_guided\""
                    << ",\"kind\":\"" << (scaffold.empty() ? "source_research_lead" : "source_derived_corollary") << "\""
                     << ",\"source_a\":\"" << jsonEscape(declaration.name) << "\",\"source_b\":\"\",\"imports\":[\""
                     << jsonEscape(leanModuleForSource(declaration.source_file)) << "\"],\"declaration\":\""
                     << jsonEscape(declaration.signature) << "\",\"source_excerpt\":\""
                     << jsonEscape(declarationExcerpt(lean_root, declaration.source_file, declaration.source_line)) << "\",\"suggested_lean_scaffold\":\""
                     << jsonEscape(scaffold) << "\",\"derived_statement\":\"" << jsonEscape(derived_statement) << "\"}";
            if (i + 1 < topical_declarations.size()) worklist << ',';
            worklist << '\n';
        }
        worklist << "  ],\n  \"rule\": \"An item becomes FORMALLY_PROVEN only when its linked DEMONSTRATOR Lean artifact verifies without sorry.\"\n}\n";
        writeText(evidence.formal_worklist_path, worklist.str());
        std::ostringstream report;
        report << "{\n  \"format\": \"mre-axioma-math-re-v1\",\n  \"status\": \""
               << (!evidence.lean_environment_ready ? "SOURCE_INDEX_WITHOUT_LEAN_MODULES" :
                   (topical_lines.empty() ? "NO_TOPIC_MATCHED_IMPORTABLE_MODULES" :
                    (candidates.empty() ? "NO_FORMALLY_VERIFIED_NONTRIVIAL_CANDIDATES" : "AVAILABLE"))) << "\",\n"
               << "  \"source_database\": \"" << jsonEscape(utf8(fs::absolute(source_database))) << "\",\n"
               << "  \"candidate_database\": \"math_re_candidates.sqlite\",\n"
               << "  \"lean_module_root\": \"" << jsonEscape(lean_root.empty() ? "" : utf8(fs::absolute(lean_root))) << "\",\n"
               << "  \"lean_package_closure_ready\": " << (closed_lean_packages ? "true" : "false") << ",\n"
               << "  \"lean_environment_ready\": " << (evidence.lean_environment_ready ? "true" : "false") << ",\n"
               << "  \"lean_environment_probe_attempted\": " << (evidence.lean_environment_probe_attempted ? "true" : "false") << ",\n"
               << "  \"lean_environment_probe_detail\": \"" << jsonEscape(evidence.lean_environment_probe_detail) << "\",\n"
               << "  \"importable_source_modules\": " << evidence.importable_source_modules << ",\n"
               << "  \"math_re_structural_proposals\": " << evidence.proposed << ",\n"
               << "  \"math_re_proposal_error\": \"" << jsonEscape(evidence.proposal_error) << "\",\n"
               << "  \"source_declarations\": " << evidence.source_declarations << ",\n"
               << "  \"discovery_declarations\": " << evidence.discovery_declarations << ",\n"
               << "  \"generated_pool\": " << generated_pool_count << ",\n"
               << "  \"formally_proven_before_quality_gate\": " << evidence.formally_proven << ",\n"
               << "  \"lean_rejected\": " << evidence.lean_rejected << ",\n  \"candidates\": [\n";
        std::ostringstream context;
        context << "Math_re discovery evidence. Only candidates marked FORMALLY_PROVEN passed the source-bound Lean gate:\n";
        if (!evidence.unstaged_discovery_ids.empty()) {
            context << "PRIORITY DISCOVERY TASK: the following topic-matched declarations are present in the complete Math_re corpus but are not staged in the portable Lean bundle. "
                    << "Their proof status is UNKNOWN to this portable run: treat them only as hypothesis material, never as established theorems. "
                    << "EXPLORATOR must choose discovery-0 and derive a falsifiable variant; do not substitute a source-N item.\n";
            for (size_t i = 0; i < discovery_declarations.size() && i < 6; ++i) {
                const auto& declaration = discovery_declarations[i];
                if (hasCompiledModuleForSource(lean_root, declaration.source_file)) continue;
                context << "- discovery-" << i << " " << declaration.source_file << ":" << declaration.source_line
                        << " " << declaration.name << " [" << declaration.signature << "]\n";
            }
        }
        if (!proposals.empty()) {
            context << "Native Math_re structural proposals (UNVERIFIED research material, not Lean-ready): "
                    << "a role may select one proposal-N only if its object statement names one of the listed source declarations. "
                    << "Do not claim it is proved and do not put Lean code on a proposal-N item.\n";
            for (size_t i = 0; i < proposals.size(); ++i) {
                const auto& proposal = proposals[i];
                context << "- proposal-" << i << " [" << proposal.strategy << "] sources: "
                        << proposal.source_a;
                if (!proposal.source_b.empty() && proposal.source_b != proposal.source_a)
                    context << " / " << proposal.source_b;
                context << "; relation: " << clipped(proposal.hypothesis_code, 700) << "\n";
                if (!evidence.structural_proposal_formal_source_ids[i].empty())
                    context << "  Lean hand-off after review: "
                            << evidence.structural_proposal_formal_source_ids[i] << " only.\n";
            }
        }
        if (!topical_declarations.empty()) {
            context << "Source-guided formal work items (PENDING_AGENT_FORMALIZATION): DEMONSTRATOR must select one source-N id, preserve it, and derive a genuinely new corollary with the listed minimal import.\n";
            for (size_t i = 0; i < topical_declarations.size(); ++i) {
                const auto& declaration = topical_declarations[i];
                context << "- source-" << i << " import " << leanModuleForSource(declaration.source_file)
                        << "; declaration:\n" << clipped(declarationExcerpt(lean_root, declaration.source_file, declaration.source_line), 1000) << "\n";
                // The executable scaffold is persisted in the worklist, but
                // deliberately not copied into the common LLM context.  On a
                // small local model it consumed the entire output budget and
                // caused every role (including non-DEMONSTRATOR roles) to
                // reproduce a truncated Lean file instead of one complete
                // research object.  The source formalizer reads this exact
                // worklist field when it is scheduled.
            }
        }
        if (!discovery_declarations.empty() && evidence.unstaged_discovery_ids.empty()) {
            context << "Broad Math_re discovery dossier (source-index evidence only; not yet eligible for Lean in this portable bundle):\n";
            for (size_t i = 0; i < discovery_declarations.size() && i < 6; ++i) {
                const auto& declaration = discovery_declarations[i];
                context << "- discovery-" << i << " " << declaration.source_file << ":" << declaration.source_line
                        << " " << declaration.name << " [" << declaration.signature << "]\n";
            }
        }
        // Keep exploratory pairings in the full audit report, but never mix
        // them into the formal handoff prompt. The model must see one clean,
        // importable source-guided agenda rather than competing proposal ids.
        for (size_t i = 0; i < candidates.size(); ++i) {
            const auto& candidate = candidates[i];
            const std::string candidate_id = "mre-candidate-" + std::to_string(candidate.id);
            evidence.candidate_ids.push_back(candidate_id);
            report << "    {\"id\":\"" << candidate_id << "\",\"ordinal\":" << i << ",\"strategy\":\"" << jsonEscape(candidate.strategy)
                   << "\",\"source_a\":\"" << jsonEscape(candidate.source_a) << "\",\"source_b\":\""
                   << jsonEscape(candidate.source_b) << "\",\"lean_status\":\"FORMALLY_PROVEN\""
                   << "\",\"hypothesis_excerpt\":\"" << jsonEscape(clipped(candidate.hypothesis_code, 1100)) << "\"}";
            if (i + 1 < candidates.size()) report << ',';
            report << '\n';
            context << "- " << candidate_id << " [" << candidate.strategy << "] sources: " << candidate.source_a
                    << " / " << candidate.source_b << "; Lean status=FORMALLY_PROVEN\n  formal hypothesis excerpt:\n"
                    << clipped(candidate.hypothesis_code, 900);
            context << "\n";
        }
        report << "  ],\n  \"structural_proposals\":[\n";
        for (size_t i = 0; i < proposals.size(); ++i) {
            const auto& proposal = proposals[i];
            const std::string proposal_id = "proposal-" + std::to_string(i);
            report << "    {\"id\":\"" << proposal_id << "\",\"ordinal\":" << i << ",\"strategy\":\"" << jsonEscape(proposal.strategy)
                   << "\",\"source_a\":\"" << jsonEscape(proposal.source_a) << "\",\"source_b\":\""
                   << jsonEscape(proposal.source_b) << "\",\"status\":\"MATH_RE_PROPOSAL_UNVERIFIED\""
                   << ",\"hypothesis_excerpt\":\"" << jsonEscape(clipped(proposal.hypothesis_code, 1000)) << "\"}";
            if (i + 1 < proposals.size()) report << ',';
            report << '\n';
        }
        report << "  ],\n  \"discovery_dossier\":[\n";
        for (size_t i = 0; i < discovery_declarations.size(); ++i) {
            const auto& declaration = discovery_declarations[i];
            report << "    {\"id\":\"discovery-" << i << "\",\"source_file\":\""
                   << jsonEscape(declaration.source_file) << "\",\"line\":" << declaration.source_line
                   << ",\"name\":\"" << jsonEscape(declaration.name) << "\",\"statement\":\""
                   << jsonEscape(declaration.signature) << "\",\"lean_staged\":"
                   << (hasCompiledModuleForSource(lean_root, declaration.source_file) ? "true" : "false")
                   << ",\"proof_status\":\""
                   << (hasCompiledModuleForSource(lean_root, declaration.source_file) ? "STAGED_REQUIRES_LEAN_CHECK" : "UNKNOWN_UNSTAGED_SOURCE")
                   << "\"}";
            if (i + 1 < discovery_declarations.size()) report << ',';
            report << '\n';
        }
        report << "  ],\n  \"topic_terms\":[";
        for (size_t i = 0; i < terms.size(); ++i) { if (i) report << ','; report << "\"" << jsonEscape(terms[i]) << "\""; }
        report << "],\n  \"topic_matches\":[";
        for (size_t i = 0; i < topical_lines.size(); ++i) { if (i) report << ','; report << "\"" << jsonEscape(topical_lines[i]) << "\""; }
        report << "],\n  \"scientific_rule\": \"Candidates must be topical, structural and nontrivial. Only local verification and Lean may upgrade evidence.\"\n}\n";
        writeText(evidence.report_path, report.str());
        evidence.available = !candidates.empty();
        if (!topical_lines.empty()) {
            context << "Topic-matched Math_re source declarations (indexed theorems/lemmas; cite them, but do not call them re-proven):\n";
            for (const auto& line : topical_lines) context << "- " << line << "\n";
        }
        if (!evidence.available) {
            if (!evidence.lean_environment_ready) {
                context << "The Math_re declaration index is readable, but the portable Lean environment is not usable for this run. ";
                if (evidence.lean_environment_probe_attempted)
                    context << "The bounded import probe reported: " << evidence.lean_environment_probe_detail << ". ";
                else
                    context << "No compiled source module passed the readiness gate. ";
                context << "No role may present an indexed declaration as Lean-verified; retain source material only as an unproven research lead.\n";
            } else if (topical_lines.empty()) {
                context << "The portable Math_re modules contain no importable declaration matched to this topic. "
                        << "The system deliberately skipped unrelated broad Lean imports; no role may claim Math_re evidence.\n";
            } else if (!evidence.source_agenda_ids.empty()) {
                context << "No source-guided work item has a Lean proof yet. This is the OPEN research queue, not a negative result: select one listed source-N item, formulate a strictly derived corollary, and let DEMONSTRATOR submit its explicit Lean proof attempt.\n";
            } else {
                context << "The source-bound Math_re discovery portfolio produced no formally verified nontrivial candidate. "
                        << "This is a negative research result, not permission to substitute a local template.\n";
            }
        }
        // The full source report remains an artifact. The local model receives
        // only a focused hand-off so that source provenance does not crowd out
        // the required single JSON research object.
        evidence.prompt_context = clipped(context.str(), 2200);
    } catch (const std::exception& error) {
        writeText(evidence.report_path,
                  "{\"format\":\"mre-axioma-math-re-v1\",\"status\":\"UNAVAILABLE\",\"detail\":\"" +
                  jsonEscape(error.what()) + "\"}\n");
        evidence.prompt_context = "Math_re specialist modules unavailable for this run: " + std::string(error.what());
    }
    return evidence;
}

int mathReAdapterSelftest(const fs::path& output_root, const fs::path& source_database, const std::string& topic) {
    check(!output_root.empty(), "Math_re adapter selftest output root is required");
    check(fs::is_regular_file(source_database), "Math_re adapter selftest source database is required");
    check(normalizeLeanPathEntry(std::string("\xEF\xBB\xBF.")) == ".",
          "Math_re adapter did not normalize a BOM-prefixed bundle root");
    const fs::path run_directory = output_root / "axioma-math-re-adapter-selftest";
    fs::create_directories(run_directory);
    const MathReEvidence evidence = prepareMathReEvidence(source_database, run_directory, 314159ULL, topic);
    check(evidence.configured, "Math_re adapter did not record its configured source");
    check(evidence.generated <= 4, "Math_re adapter generated an unexpected candidate count");
    check(evidence.structural_proposal_ids.size() == static_cast<size_t>(evidence.proposed),
          "Math_re structural proposals were not exposed to the coordinator");
    check(evidence.structural_proposal_source_names.size() == evidence.structural_proposal_ids.size(),
          "Math_re structural proposal provenance was not preserved");
    if (!topic.empty()) check(evidence.discovery_declarations > 0,
                              "Math_re adapter did not expose any topic-matched discovery declarations");
    if (evidence.available) check(!evidence.candidate_ids.empty(), "Math_re adapter did not identify its source candidates");
    check(fs::is_regular_file(evidence.report_path), "Math_re adapter did not write its audit report");
    check(fs::is_regular_file(evidence.formal_worklist_path), "Math_re adapter did not write its formal worklist");
    const std::string report = [&] { std::ifstream in(evidence.report_path, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()); }();
    if (!topic.empty()) check(report.find("\"discovery_dossier\"") != std::string::npos,
                              "Math_re adapter report did not persist its discovery dossier");
    check(fs::is_regular_file(run_directory / "math_re_candidates.sqlite"), "Math_re adapter did not write its isolated candidate database");
    return 0;
}

} // namespace mre::axioma
