#include "lume/cuda_dsp.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#if defined(__linux__) || defined(__APPLE__)
#include <dlfcn.h>
#endif

namespace lume {

#ifdef LUME_HAS_CUDA
namespace cuda_backend {
bool query_cuda_device(ComputeBackendInfo& info);
bool run_cuda_woodworth_3d(
    const float* near_ch,
    const float* far_ch,
    const float* pinna_ch,
    size_t num_frames,
    float itd_samples,
    bool right_ear_closer,
    float wet,
    const kernels::ReflectionTap taps[5],
    float* out_l,
    float* out_r);
bool run_cuda_spectrum_64bins(
    const float* mono_window,
    size_t window_len,
    float sample_rate,
    std::array<float, kernels::kSpectrumBins>& out_bins_db);
bool run_cuda_zoe_shimmer_fuse(
    const float* dry_mono,
    const float* tract_reson,
    const float* voiced_gate,
    size_t num_frames,
    float sample_rate,
    float* out_fused);
}  // namespace cuda_backend
#endif

namespace {

bool probe_cuda_driver_runtime(int& dev_count, std::string& dev_name) {
    dev_count = 0;
    dev_name.clear();
#if defined(__linux__)
    void* handle = ::dlopen("libcuda.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!handle) return false;
    using CuInitFn = int (*)(unsigned int);
    using CuDeviceGetCountFn = int (*)(int*);
    using CuDeviceGetNameFn = int (*)(char*, int, int);
    auto cu_init = reinterpret_cast<CuInitFn>(::dlsym(handle, "cuInit"));
    auto cu_count = reinterpret_cast<CuDeviceGetCountFn>(::dlsym(handle, "cuDeviceGetCount"));
    auto cu_name = reinterpret_cast<CuDeviceGetNameFn>(::dlsym(handle, "cuDeviceGetName"));
    bool ok = false;
    if (cu_init && cu_count && cu_init(0) == 0 && cu_count(&dev_count) == 0 && dev_count > 0) {
        ok = true;
        char buf[128] = {0};
        if (cu_name && cu_name(buf, sizeof(buf) - 1, 0) == 0) {
            dev_name = buf;
        }
    }
    ::dlclose(handle);
    return ok;
#else
    return false;
#endif
}

}  // namespace

ComputeBackendInfo query_compute_backend() {
    ComputeBackendInfo info;
#ifdef LUME_HAS_CUDA
    info.cuda_compiled = true;
    if (cuda_backend::query_cuda_device(info)) {
        return info;
    }
#endif
#if defined(__AVX2__)
    info.avx2_simd_active = true;
#endif
    int drv_count = 0;
    std::string drv_name;
    if (probe_cuda_driver_runtime(drv_count, drv_name)) {
        info.cuda_driver_present = true;
        info.cuda_device_count = drv_count;
        info.device_name = drv_name;
    }
    if (info.avx2_simd_active) {
        info.active_backend = "C++20 AVX2/FMA SIMD (Unified CUDA Host/Device Kernel Parity)";
    } else {
        info.active_backend = "C++20 Vectorized CPU (Unified CUDA Host/Device Kernel Parity)";
    }
    return info;
}

void accelerate_woodworth_3d_reflections(
    const float* near_ch,
    const float* far_ch,
    const float* pinna_ch,
    size_t num_frames,
    float itd_samples,
    bool right_ear_closer,
    float wet,
    const kernels::ReflectionTap taps[5],
    float* out_l,
    float* out_r) {
    if (num_frames == 0) return;
#ifdef LUME_HAS_CUDA
    static const ComputeBackendInfo kBackend = query_compute_backend();
    if (kBackend.cuda_device_active && num_frames >= 2048) {
        if (cuda_backend::run_cuda_woodworth_3d(
                near_ch, far_ch, pinna_ch, num_frames, itd_samples,
                right_ear_closer, wet, taps, out_l, out_r)) {
            return;
        }
    }
#endif
    for (size_t i = 0; i < num_frames; ++i) {
        kernels::woodworth_binaural_frame(
            near_ch, far_ch, pinna_ch, num_frames, i,
            itd_samples, right_ear_closer, wet, taps, out_l[i], out_r[i]);
    }
}

void accelerate_spectrum_64bins(
    const float* mono_frames,
    size_t num_frames,
    float sample_rate,
    std::array<float, kernels::kSpectrumBins>& out_bins_db) {
    if (num_frames < 32 || sample_rate <= 0.0f) {
        out_bins_db.fill(-60.0f);
        return;
    }
    const size_t win_len = std::min(num_frames, kernels::kSpectrumWindow);
    const float* tail = mono_frames + (num_frames - win_len);

#ifdef LUME_HAS_CUDA
    static const ComputeBackendInfo kBackend = query_compute_backend();
    if (kBackend.cuda_device_active && win_len == kernels::kSpectrumWindow) {
        if (cuda_backend::run_cuda_spectrum_64bins(tail, win_len, sample_rate, out_bins_db)) {
            return;
        }
    }
#endif
    std::array<float, kernels::kSpectrumWindow> windowed{};
    const float denom = static_cast<float>(std::max<size_t>(1, win_len - 1));
    for (size_t i = 0; i < win_len; ++i) {
        float hann = 0.5f * (1.0f - std::cos(2.0f * kernels::kPiF * static_cast<float>(i) / denom));
        windowed[i] = tail[i] * hann;
    }
    for (size_t bin = 0; bin < kernels::kSpectrumBins; ++bin) {
        out_bins_db[bin] = kernels::compute_log_spectrum_bin_db(windowed.data(), win_len, sample_rate, bin);
    }
}

void accelerate_zoe_shimmer_fuse(
    const float* dry_mono,
    const float* tract_reson,
    const float* voiced_gate,
    size_t num_frames,
    float sample_rate,
    float* out_fused) {
    if (num_frames == 0) return;
#ifdef LUME_HAS_CUDA
    static const ComputeBackendInfo kBackend = query_compute_backend();
    if (kBackend.cuda_device_active && num_frames >= 2048) {
        if (cuda_backend::run_cuda_zoe_shimmer_fuse(
                dry_mono, tract_reson, voiced_gate, num_frames, sample_rate, out_fused)) {
            return;
        }
    }
#endif
    for (size_t i = 0; i < num_frames; ++i) {
        out_fused[i] = kernels::zoe_shimmer_fuse_sample(
            dry_mono[i], tract_reson[i], voiced_gate[i], i, sample_rate);
    }
}

}  // namespace lume
