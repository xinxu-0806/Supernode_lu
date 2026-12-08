// Software simulation of the shell (TAPA threads): runs the planner's streams of a matrix through Shell and compares the FACT image after the run, byte for byte,
// with the golden run with FACTOR as a no-op (the shell's diagonal-unit placeholder): snlu_golden --factor-noop writes result_noop.bin.
// Usage: tb_shell DIR   (DIR from snlu_plan; needs memq.bin compq.bin fact.bin result_noop.bin)
#include <ap_int.h>
#include <tapa.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
using Word = ap_uint<512>;
void Shell(tapa::mmap<Word> fact, tapa::mmap<Word> memq, tapa::mmap<Word> compq, tapa::mmap<Word> log, uint32_t memq_beats, uint32_t compq_beats);
static std::vector<Word> load(const std::string& p) {
  std::ifstream f(p, std::ios::binary); std::vector<char> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  std::vector<Word> w(b.size() / 64);
  for (size_t i = 0; i < w.size(); ++i) for (int k = 0; k < 16; ++k) { uint32_t u; std::memcpy(&u, &b[i * 64 + 4 * k], 4); w[i].range(32 * k + 31, 32 * k) = u; }
  return w;
}
int main(int argc, char** argv) {
  if (argc != 2) { std::fprintf(stderr, "usage: tb_shell DIR\n"); return 2; }
  const std::string d = argv[1];
  auto memq = load(d + "/memq.bin"), compq = load(d + "/compq.bin"), fact = load(d + "/fact.bin"), want = load(d + "/result_noop.bin");
  std::vector<Word> log(64, 0);
  tapa::invoke(Shell, "", tapa::read_write_mmap<Word>(fact), tapa::read_only_mmap<Word>(memq), tapa::read_only_mmap<Word>(compq), tapa::write_only_mmap<Word>(log),
               (uint32_t)memq.size(), (uint32_t)compq.size());
  size_t bad = 0, first = ~size_t(0);
  for (size_t i = 0; i < fact.size(); ++i) if (fact[i] != want[i]) { ++bad; if (first == ~size_t(0)) first = i; }
  const uint32_t st = log[0].range(31, 0).to_uint(), ld = log[0].range(127, 96).to_uint(), sto = log[0].range(159, 128).to_uint(), cp = log[0].range(191, 160).to_uint();
  std::printf("shell csim: %zu beats compared, %zu differ%s; LOG status %u, LD %u, ST %u, CP %u\n", fact.size(), bad,
              bad ? (" (first at beat " + std::to_string(first) + ")").c_str() : "", st, ld, sto, cp);
  { FILE* o = std::fopen((d + "/result_shell.bin").c_str(), "wb"); for (auto& b : fact) for (int k = 0; k < 16; ++k) { uint32_t u = b.range(32 * k + 31, 32 * k).to_uint(); std::fwrite(&u, 4, 1, o); } std::fclose(o); }
  std::printf(bad || st != 1 ? "SHELL CSIM FAILED\n" : "SHELL CSIM PASSED\n");
  return bad || st != 1;
}
