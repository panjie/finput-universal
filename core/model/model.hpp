#pragma once
#include <filesystem>
namespace finput::model {
struct Status {
  bool chinese, reranker, lattice, japanese;
};
void start(const std::filesystem::path &dir, bool synchronous);
Status status();
void stop();
} // namespace finput::model
