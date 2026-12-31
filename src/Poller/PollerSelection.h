#ifndef ZLTOOLKIT_POLLERSELECTION_H
#define ZLTOOLKIT_POLLERSELECTION_H

#include <cstddef>
#include <vector>

namespace toolkit {
namespace detail {

// Candidates are added in rotating order after the fd threshold check.
class PollerSelection {
public:
	struct Candidate {
		std::size_t index;
		std::size_t fd;
		std::size_t pending;
		int load;
	};

	void clear() {
		_candidates.clear();
	}

	void add(Candidate candidate) {
		if (_candidates.empty() || candidate.load < _min_load) {
			_min_load = candidate.load;
		}
		_candidates.emplace_back(candidate);
	}

	const Candidate *best(int tolerance) const {
		// Anchor the band to the minimum, not the previous winner (e.g. 10, 13, 16).
		const Candidate *result = nullptr;
		for (const auto &candidate : _candidates) {
			if (candidate.load <= _min_load + tolerance && (!result || candidate.fd < result->fd)) {
				result = &candidate;
			}
		}
		return result;
	}

private:
	std::vector<Candidate> _candidates;
	int _min_load = 0;
};

} // namespace detail
} // namespace toolkit

#endif // ZLTOOLKIT_POLLERSELECTION_H