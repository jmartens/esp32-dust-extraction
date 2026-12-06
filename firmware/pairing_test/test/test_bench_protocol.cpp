#include <cassert>
#include <cstdint>
#include <span>

#include "../main/bench_protocol.hpp"

int main() {
  const bench::Address sensor{1, 2, 3, 4, 5, 6};
  const bench::Address other{1, 2, 3, 4, 5, 7};
  const auto discover = bench::packet(bench::kDiscover, {});
  const auto accepted = bench::packet(bench::kAccepted, sensor);
  assert(bench::valid(discover, bench::kDiscover));
  assert(!bench::addressed_to(discover, sensor));
  assert(bench::addressed_to(accepted, sensor));
  assert(!bench::addressed_to(accepted, other));
  for (std::size_t n = 0; n < accepted.size(); ++n) {
    assert(!bench::addressed_to(std::span(accepted).first(n), sensor));
  }
  auto corrupt = accepted;
  corrupt[3] = 2;
  assert(!bench::addressed_to(corrupt, sensor));
}
