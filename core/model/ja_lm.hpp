#pragma once
#include <filesystem>
#include <string>

namespace jaLm {

// The package's weights and lattice stay fixed for the life of the broker.
void startLoad(const std::filesystem::path &directory, bool synchronous = false);
void shutdown();
bool isReady();
bool isLatticeReady();

// The cheapest lattice path for a reading under the model's rescored edges.
// Returns its surface, its cost and the cost of spelling the draft text; the
// latter is infinite when the lattice cannot spell the draft.
bool convert(const std::string &reading, const std::string &context, const std::string &draft,
             std::string &text, double &best, double &draftCost);

struct Diagnosis {
  std::string bestSurface;
  double bestCost = 0;
  double firstCost = 0;
  double expectedCost = 0;
  double neutralFirstCost = 0;
  double neutralExpectedCost = 0;
};

// Diagnostic helper for attribution benchmarks: scores first and expected surfaces
// on the full S9-rescored lattice (with and without context) without skipping direct matches.
bool diagnose(const std::string &reading, const std::string &context,
              const std::string &firstSurface, const std::string &expectedSurface,
              Diagnosis &out);

} // namespace jaLm
