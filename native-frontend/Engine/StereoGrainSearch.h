#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif
#if defined(SYZYGY_GRAIN_PROFILE)
#include <chrono>
#endif

namespace syzygy::experimental {

// Grain-boundary search over the deck's prepared PCM, independent of transport
// and output timing.
class StereoGrainSearch {
public:
#if defined(SYZYGY_GRAIN_PROFILE)
    // Finite test target only; no production clock or real-time telemetry.
    struct Profile {std::uint64_t calls=0,candidates=0;double milliseconds=0;};
    static Profile& profile()noexcept{static thread_local Profile value;return value;}
#endif
    struct Workspace {
#if defined(_M_X64) || defined(__SSE2__)
        // At most two 12.5 ms search sides and one 15 ms window
        // at the maximum 192 kHz track rate, plus rounding room.
        std::array<std::array<double,2>,2*2400+2880+4> samples;
#endif
    };
    struct Query {
        std::span<const float> left, right;
        double trackRate = 48000, outputRate = 48000;
        double previousStartSeconds = 0, desiredStartSeconds = 0;
        int overlapFrames = 360;
        Workspace* workspace = nullptr; // Owned by the single render consumer.
    };
    enum class Status { invalidInput, boundaryFallback, quietFallback, noMatch, matched };
    struct Result {
        double startSeconds = 0, score = 0;
        int shiftFrames = 0, candidateCount = 0, channelsUsed = 0;
        Status status = Status::invalidInput;
    };

    static Result find(const Query& q, bool dcInvariant=true, bool packedStereo=true) noexcept {
#if defined(SYZYGY_GRAIN_PROFILE)
        struct TimedSearch {
            std::chrono::steady_clock::time_point begin=std::chrono::steady_clock::now();
            ~TimedSearch(){auto& p=profile();++p.calls;p.milliseconds+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();}
        } timedSearch;
#endif
        Result result;
        if (!std::isfinite(q.desiredStartSeconds)) return result;
        result.startSeconds = q.desiredStartSeconds;
        // Bounds make conversion and real-time work finite before any casts.
        if (!std::isfinite(q.trackRate) || !std::isfinite(q.outputRate)
            || !std::isfinite(q.previousStartSeconds)
            || q.trackRate < 8000 || q.trackRate > 192000
            || q.outputRate < 8000 || q.outputRate > 192000
            || q.overlapFrames < 1 || q.overlapFrames > 5760
            || q.left.empty()) return result;
        const int window = static_cast<int>(std::floor(.015 * q.outputRate + .5));
        const int reach = static_cast<int>(std::floor(.0125 * q.trackRate + .5));
        const double stride = q.trackRate / q.outputRate;
        const double reference = q.previousStartSeconds * q.trackRate + q.overlapFrames * stride;
        const double desired = q.desiredStartSeconds * q.trackRate;
        const auto size = q.right.empty() ? q.left.size() : std::min(q.left.size(), q.right.size());
        if (!std::isfinite(reference) || !std::isfinite(desired)
            || reference < 0 || desired - reach < 0
            || reference + window * stride + 2 >= static_cast<double>(size)
            || desired + reach + window * stride + 2 >= static_cast<double>(size)) {
            result.status = Status::boundaryFallback;
            return result;
        }
        const std::array<std::span<const float>, 2> channels { q.left, q.right };
        // Fixed stack scratch, filled only for active corrected searches. PCM is
        // immutable for this call; reference samples need not be indexed again
        // for every candidate. 15 ms at the numeric 192 kHz bound = 2880.
        constexpr int maximumWindow=2880;
        if(window>maximumWindow)return result;
        std::array<std::array<double,2>,maximumWindow> referenceSamples;
        std::array<double, 2> referenceEnergy {}, referenceMean {};
        std::array<bool, 2> active {};
        for (int channel = 0; channel < 2; ++channel) {
            if (channels[channel].empty()) continue;
            double energy = 0;
            for (int i = 0; i < window; ++i) {
                const double sample = channels[channel][static_cast<std::size_t>(reference + i * stride)];
                if (!std::isfinite(sample)) return result;
                if(dcInvariant){
                    referenceSamples[static_cast<std::size_t>(i)][channel]=sample;
                    const double delta=sample-referenceMean[channel];
                    referenceMean[channel]+=delta/(i+1);
                    energy+=delta*(sample-referenceMean[channel]);
                }else energy += sample * sample;
            }
            referenceEnergy[channel] = energy;
            if(dcInvariant)for(int i=0;i<window;++i)referenceSamples[static_cast<std::size_t>(i)][channel]-=referenceMean[channel];
            // Ignore references without AC activity in corrected mode; never collapse stereo to L+R, which
            // loses anti-phase material. Normalize each audible channel so a
            // quiet but valid right channel participates in the decision.
            active[channel] = energy > window * 1e-12;
            result.channelsUsed += active[channel] ? 1 : 0;
        }
        if (result.channelsUsed == 0) {
            result.status = Status::quietFallback;
            return result;
        }
#if defined(_M_X64) || defined(__SSE2__)
        // All candidates revisit this same span. Convert and verify it once.
        // A non-finite sample leaves the scalar per-candidate checks in use.
        auto* packed=q.workspace?&q.workspace->samples:nullptr;
        const auto packStart=static_cast<std::size_t>(desired-reach);
        const auto packEnd=static_cast<std::size_t>(desired+reach+(window-1)*stride);
        bool usePacked=packed&&dcInvariant&&packedStereo&&active[0]&&active[1]&&
                       packEnd-packStart<packed->size();
        if(usePacked)for(auto i=packStart;i<=packEnd;++i){
            const double l=channels[0][i],r=channels[1][i];
            if(!std::isfinite(l)||!std::isfinite(r)){usePacked=false;break;}
            (*packed)[i-packStart]={l,r};
        }
#else
        (void)packedStereo;
#endif
        const double lag = reference - desired;
        const double lower = std::abs(lag) > .7 * reach && lag < 0 ? -.35 * reach : -reach;
        const double upper = std::abs(lag) > .7 * reach && lag > 0 ? .35 * reach : reach;
        double bestScore = -INFINITY;
        int bestShift = 0;
        const auto consider = [&](int shift) {
            if (shift < lower || shift > upper) return;
            double score = 0;
            if(dcInvariant){
                std::array<double,2> dot{},energy{},sum{},baseline{};
#if defined(_M_X64) || defined(__SSE2__)
                if(packedStereo&&active[0]&&active[1]){
                    // Both lanes retain the scalar sample and accumulation order.
                    const double start=desired+shift;
                    const auto first=static_cast<std::size_t>(start);
                    const auto origin=usePacked?_mm_loadu_pd((*packed)[first-packStart].data()):
                        _mm_set_pd(channels[1][first],channels[0][first]);
                    auto sums=_mm_setzero_pd(),energies=_mm_setzero_pd(),dots=_mm_setzero_pd();
                    const auto accumulate=[&](int i,__m128d sample){
                        const auto value=_mm_sub_pd(sample,origin);
                        const auto previous=_mm_loadu_pd(referenceSamples[static_cast<std::size_t>(i)].data());
                        sums=_mm_add_pd(sums,value);energies=_mm_add_pd(energies,_mm_mul_pd(value,value));dots=_mm_add_pd(dots,_mm_mul_pd(previous,value));
                    };
                    // With unit stride and room below the next integer, the
                    // rounded floating-point index cannot cross that boundary.
                    const double fraction=start-static_cast<double>(first);
                    const auto roundingBound=std::numeric_limits<double>::epsilon()*(start+window);
                    if(usePacked){
                        const auto* region=packed->data();
                        const auto* firstPacked=region+(first-packStart);
                        if(stride==1 && fraction<1-roundingBound){
                            for(int i=0;i<window;++i)accumulate(i,_mm_loadu_pd(firstPacked[i].data()));
                        }else if(stride==.5&&(fraction<.5-roundingBound||(fraction>=.5&&fraction<1-roundingBound))){
                            // Half-rate sources visit each index twice. Near a rounding boundary,
                            // retain the floating-point lookup below.
                            int i=0;
                            if(fraction>=.5)accumulate(i++,_mm_loadu_pd((firstPacked++)->data()));
                            for(;i+1<window;i+=2){
                                const auto value=_mm_sub_pd(_mm_loadu_pd((firstPacked++)->data()),origin);
                                const auto square=_mm_mul_pd(value,value);
                                const auto previous=_mm_loadu_pd(referenceSamples[static_cast<std::size_t>(i)].data());
                                const auto next=_mm_loadu_pd(referenceSamples[static_cast<std::size_t>(i+1)].data());
                                // Reuse the candidate sample and square, retaining each addition in order.
                                sums=_mm_add_pd(_mm_add_pd(sums,value),value);
                                energies=_mm_add_pd(_mm_add_pd(energies,square),square);
                                dots=_mm_add_pd(_mm_add_pd(dots,_mm_mul_pd(previous,value)),_mm_mul_pd(next,value));
                            }
                            if(i<window)accumulate(i,_mm_loadu_pd(firstPacked->data()));
                        }else for(int i=0;i<window;++i){
                            const auto b=static_cast<std::size_t>(start+i*stride);
                            accumulate(i,_mm_loadu_pd(region[b-packStart].data()));
                        }
                    }else {
                        const auto finiteLimit=_mm_set1_pd(std::numeric_limits<double>::max());
                        const auto sign=_mm_set1_pd(-0.0);
                        for(int i=0;i<window;++i){
                            const auto b=static_cast<std::size_t>(start+i*stride);
                            const auto sample=_mm_set_pd(channels[1][b],channels[0][b]);
                            if(_mm_movemask_pd(_mm_cmple_pd(_mm_andnot_pd(sign,sample),finiteLimit))!=3)return;
                            accumulate(i,sample);
                        }
                    }
                    _mm_storeu_pd(sum.data(),sums);_mm_storeu_pd(energy.data(),energies);_mm_storeu_pd(dot.data(),dots);
                }else
#endif
                // Scalar/one-active-channel fallback has the same arithmetic.
                for(int channel=0;channel<2;++channel)if(active[channel]){
                    baseline[channel]=channels[channel][static_cast<std::size_t>(desired+shift)];
                    for (int i = 0; i < window; ++i) {
                        const auto b = static_cast<std::size_t>(desired + shift + i * stride);
                        const double sample=channels[channel][b];if(!std::isfinite(sample))return;
                        // One shifted value is exactly zero; cancellation of
                        // this variance is bounded by window, not DC magnitude.
                        const double value=sample-baseline[channel];
                        sum[channel]+=value;energy[channel]+=value*value;
                        dot[channel]+=referenceSamples[static_cast<std::size_t>(i)][channel]*value;
                    }
                }
                for(int channel=0;channel<2;++channel)if(active[channel]){
                    // An active reference facing a constant candidate contributes zero,
                    // rather than disappearing from the stereo denominator.
                    const double variance=std::max(0.0,energy[channel]-sum[channel]*sum[channel]/window);
                    if(variance>window*1e-12)score+=dot[channel]/std::sqrt(variance*referenceEnergy[channel]);
                }
            }else for(int channel=0;channel<2;++channel){
                if(!active[channel])continue;double dot=0,energy=0;
                // Keep native-reference arithmetic and sample ordering intact.
                for(int i=0;i<window;++i){
                    const auto a=static_cast<std::size_t>(reference+i*stride),b=static_cast<std::size_t>(desired+shift+i*stride);
                    const double sample=channels[channel][b];if(!std::isfinite(sample))return;
                    dot+=channels[channel][a]*sample;energy+=sample*sample;
                }
                score+=dot/std::sqrt((energy+1e-9)*(referenceEnergy[channel]+1e-9));
            }
            score = score / result.channelsUsed - .02 * std::abs(shift) / reach;
            ++result.candidateCount;
#if defined(SYZYGY_GRAIN_PROFILE)
            ++profile().candidates;
#endif
            // Strict comparison preserves deterministic first-winner ordering.
            if (score > bestScore) { bestScore = score; bestShift = shift; }
        };
        for (int shift = -reach; shift <= reach; shift += 8) consider(shift);
        const int first = std::max(-reach, bestShift - 7), last = std::min(reach, bestShift + 7);
        for (int shift = first; shift <= last; ++shift) consider(shift);
        result.score = std::isfinite(bestScore) ? bestScore : 0;
        result.status = Status::noMatch;
        if (bestScore > 0) {
            result.shiftFrames = bestShift;
            result.startSeconds += bestShift / q.trackRate;
            result.status = Status::matched;
        }
        return result;
    }
};
}
