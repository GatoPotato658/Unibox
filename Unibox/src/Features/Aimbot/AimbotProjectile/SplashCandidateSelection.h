#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

template <typename TCandidate, typename FIsSeam, typename FLess, typename FEligible>
inline void SelectSplashCandidates(std::vector<TCandidate>& vOut, const std::vector<TCandidate>* pRanked,
	std::size_t iLimit, bool bSort, bool bHasSeams, FIsSeam fIsSeam, FLess fLess, FEligible fEligible)
{
	if (pRanked || !iLimit)
		vOut.clear();
	if (!iLimit)
		return;

	const auto& vPool = pRanked ? *pRanked : vOut;
	std::size_t iSorted = vPool.size();
	if (!pRanked && bSort)
	{
		if (!bHasSeams && iLimit < vOut.size())
		{
			iSorted = iLimit;
			std::partial_sort(vOut.begin(), vOut.begin() + iSorted, vOut.end(), fLess);
		}
		else
			std::sort(vOut.begin(), vOut.end(), fLess);
	}
	else if (!pRanked && bHasSeams)
	{
		auto itSeam = std::stable_partition(vOut.begin(), vOut.end(), [&](const TCandidate& tCandidate)
		{
			return !fIsSeam(tCandidate);
		});
		std::stable_sort(itSeam, vOut.end(), fLess);
	}

	std::size_t iRemaining[2] = { iLimit, bHasSeams ? iLimit : 0 };
	std::size_t iKeep = 0;
	for (std::size_t i = 0; i < vPool.size(); ++i)
	{
		if (i == iSorted)
			std::sort(vOut.begin() + i, vOut.end(), fLess);

		const auto& tCandidate = vPool[i];
		auto& iBudget = iRemaining[fIsSeam(tCandidate) ? 1 : 0];
		if (!iBudget || !fEligible(tCandidate))
			continue;

		if (pRanked)
			vOut.push_back(tCandidate);
		else
			vOut[iKeep++] = tCandidate;
		--iBudget;
		if (!iRemaining[0] && !iRemaining[1])
			break;
	}
	if (!pRanked)
		vOut.resize(iKeep);
}
