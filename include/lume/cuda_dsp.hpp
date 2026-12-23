#pragma once

#include "lume_kernels.cuh"

#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace lume {

struct ComputeBackendInfo {
    bool cuda_compiled = false;
    bool cuda_driver_present = false;
    bool cuda_device_active = false;
    bool avx2_simd_active = false;
    int cuda_device_count = 0;
    std::string active_backend;
    std::string device_name;
    int compute_major = 0;
    int compute_minor = 0;
    size_t vram_bytes = 0;
};

[[nodiscard]] ComputeBackendInfo query_compute_backend();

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
    float* out_r);

void accelerate_spectrum_64bins(
    const float* mono_frames,
    size_t num_frames,
    float sample_rate,
    std::array<float, kernels::kSpectrumBins>& out_bins_db);

void accelerate_zoe_shimmer_fuse(
    const float* dry_mono,
    const float* tract_reson,
    const float* voiced_gate,
    size_t num_frames,
    float sample_rate,
    float* out_fused);

}  // namespace lume
