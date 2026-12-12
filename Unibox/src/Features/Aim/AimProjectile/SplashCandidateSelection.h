#pragma once

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

template <typename TCandidate, typename FIsSeam, typename FSeamLess>
inline void LimitUnsortedSplashCandidates(std::vector<TCandidate>& vCandidates, std::size_t iNormalLimit, std::size_t iSeamLimit, FIsSeam&& fIsSeam, FSeamLess&& fSeamLess)
{
	auto itSeam = std::stable_partition(vCandidates.begin(), vCandidates.end(), [&](const TCandidate& tCandidate)
		{
			return !fIsSeam(tCandidate);
		});
	std::stable_sort(itSeam, vCandidates.end(), std::forward<FSeamLess>(fSeamLess));

	if (std::size_t(itSeam - vCandidates.begin()) > iNormalLimit)
		itSeam = vCandidates.erase(vCandidates.begin() + iNormalLimit, itSeam);
	if (std::size_t(vCandidates.end() - itSeam) > iSeamLimit)
		vCandidates.erase(itSeam + iSeamLimit, vCandidates.end());
}
