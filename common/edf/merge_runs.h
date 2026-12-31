// Sorts a list that is a few ascending runs end to end (what several ordered sets walked one after another give) by
// merging the runs: n times log2(runs) steps, where a sort takes n times log2(n) and mispredicts each of them. Stable.
// `spare` holds at least `n`. Returns the sorted rows: `rows` or `spare`.
#pragma once
#include <algorithm>

namespace edf {
template<class T,class Less> T* MergeRuns(T* rows,T* spare,int n,Less less) noexcept {
    for(;;) {
        int at=0,runs=0;
        while(at<n) {
            int mid=at+1;
            while(mid<n && !less(rows[mid],rows[mid-1]))++mid;
            int end=mid;
            if(mid<n) {
                ++end;
                while(end<n && !less(rows[end],rows[end-1]))++end;
            }
            if(!at && mid==n)return rows;   // one run: sorted
            std::merge(rows+at,rows+mid,rows+mid,rows+end,spare+at,less);
            at=end;++runs;
        }
        std::swap(rows,spare);
        if(runs<=1)return rows;
    }
}
}  // namespace edf
