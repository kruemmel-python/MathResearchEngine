#pragma once

#include "common.hpp"

namespace mre::axioma {

struct MathReEvidence {
    bool configured = false;
    bool source_readable = false;
    bool lean_environment_ready = false;
    bool lean_environment_probe_attempted = false;
    std::string lean_environment_probe_detail;
    bool available = false;
    int importable_source_modules = 0;
    int proposed = 0;
    std::string proposal_error;
    int generated = 0;
    int source_declarations = 0;
    // Topic-matched declarations from the complete read-only corpus.  These
    // feed discovery even when the portable installation has not yet staged
    // their .olean dependencies for formalization.
    int discovery_declarations = 0;
    int numerically_survived = 0;
    int counterexamples = 0;
    int formally_proven = 0;
    int lean_rejected = 0;
    std::vector<std::string> candidate_ids;
    // Generated agendas are not proven results, but are stable provenance
    // handles for a later team refinement and Lean attempt.
    std::vector<std::string> structural_proposal_ids;
    // Each proposal is traced to the declarations from which Math_re built
    // it.  The coordinator uses this to reject a role that merely repeats a
    // proposal id without engaging with either source declaration.
    std::vector<std::vector<std::string>> structural_proposal_source_names;
    // A proposal may be explored even when one of its sources is not in the
    // portable bundle.  If one source is staged, this records the exact
    // source-N work item that DEMONSTRATOR may formalize after team review.
    // An empty entry means no Lean hand-off is currently possible.
    std::vector<std::string> structural_proposal_formal_source_ids;
    std::vector<std::string> source_agenda_ids;
    std::vector<std::string> source_agenda_declaration_names;
    // Exact, source-derived statements supplied by the native transformation
    // registry.  Empty means the item is only a research lead, not yet a
    // constructed corollary.
    std::vector<std::string> source_agenda_derived_statements;
    std::vector<std::string> discovery_ids;
    std::vector<std::string> discovery_declaration_names;
    std::vector<std::string> unstaged_discovery_ids;
    // Machine-readable source-bound agenda for the agent-to-Lean handoff.
    fs::path formal_worklist_path;
    fs::path report_path;
    std::string prompt_context;
};

// Runs Math_re's source-bound candidate generator in an isolated run database.
// It never writes to the supplied source corpus.
MathReEvidence prepareMathReEvidence(const fs::path& source_database, const fs::path& run_directory,
                                     uint64_t seed, const std::string& topic = {});
int mathReAdapterSelftest(const fs::path& output_root, const fs::path& source_database,
                          const std::string& topic = {});

} // namespace mre::axioma
