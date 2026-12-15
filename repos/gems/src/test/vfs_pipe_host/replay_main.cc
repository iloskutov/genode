/*
 * \brief  Runs a fuzz target on fixed inputs, without libFuzzer
 * \date   2026-12-15
 *
 * The fuzz target as a plain host test: an empty input first, then every
 * file of the directories (or files) given. Built with any compiler, so the
 * gcov coverage build includes the seeds and the regression inputs.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(uint8_t const *, size_t);

static unsigned run(std::filesystem::path const &p)
{
	std::ifstream f(p, std::ios::binary);
	std::vector<uint8_t> data { std::istreambuf_iterator<char>(f), { } };
	LLVMFuzzerTestOneInput(data.data(), data.size());
	return 1;
}

int main(int argc, char **argv)
{
	LLVMFuzzerTestOneInput(nullptr, 0);
	unsigned n = 1;

	for (int i = 1; i < argc; i++) {
		std::filesystem::path const p { argv[i] };
		if (std::filesystem::is_directory(p)) {
			for (auto const &e : std::filesystem::directory_iterator(p))
				if (e.is_regular_file()) n += run(e.path());
		} else if (std::filesystem::exists(p)) {
			n += run(p);
		}
	}
	printf("%s: %u inputs replayed\n", argv[0], n);
	return 0;
}
