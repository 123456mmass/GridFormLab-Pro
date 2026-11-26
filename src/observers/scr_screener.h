#ifndef GFL_HYBRID_OBSERVERS_SCR_SCREENER_H
#define GFL_HYBRID_OBSERVERS_SCR_SCREENER_H

#include "devices/device_registry.h"

#include <complex>
#include <vector>

namespace gfl::obs {

struct ScrEval {
    double z_th_pu = -1.0;
    double v0_mag_pu = 0.0;
    double rated_pu = 0.0;
    double scr = -1.0;
};

struct ScrFailureDetail {
    int weakest_ibr = -1;
    double weakest_scr = 1e300;
};

// Evaluates PCC Thevenin impedance at target_ibr's bus given the live network Ycur,
// online SGs behind transient reactance X'd, and a candidate set of GFM indices behind z_gfm.
bool evaluate_pcc_scr(int target_ibr,
                      const std::vector<int>& gfm_set,
                      const std::vector<std::complex<double>>& ycur,
                      const dev::DeviceRuntimeAllocation& alloc,
                      const std::vector<double>& v0_mag,
                      const std::vector<int>& sg_online,
                      double z_gfm_pu,
                      ScrEval& out);

// Returns true iff every online IBR outside gfm_set clears scr > scr_star.
bool scr_subset_admissible(const std::vector<int>& gfm_set,
                           const std::vector<std::complex<double>>& ycur,
                           const dev::DeviceRuntimeAllocation& alloc,
                           const std::vector<double>& v0_mag,
                           const std::vector<int>& sg_online,
                           const std::vector<int>& ibr_online,
                           double scr_star,
                           double z_gfm_pu,
                           ScrFailureDetail* detail_out = nullptr);

// Enumerates smallest subset of online IBRs making all remaining online GFLs pass scr > scr_star.
std::vector<int> find_min_scr_gfm_set(const std::vector<std::complex<double>>& ycur,
                                      const dev::DeviceRuntimeAllocation& alloc,
                                      const std::vector<double>& v0_mag,
                                      const std::vector<int>& sg_online,
                                      const std::vector<int>& ibr_online,
                                      double scr_star,
                                      int n_required,
                                      double z_gfm_pu);

// Caches per-IBR SCR and J_scr = clamp(SCR*/max(SCR, 1e-9) - 1, 0, 1) keyed on (ycur_epoch, masks).
class ScrScreener {
public:
    void reset(int n_ibr);

    void update_if_needed(long ycur_epoch,
                          const std::vector<std::complex<double>>& ycur,
                          const dev::DeviceRuntimeAllocation& alloc,
                          const std::vector<double>& v0_mag,
                          const std::vector<int>& sg_online,
                          const std::vector<int>& ibr_online,
                          const std::vector<IbrMode>& ibr_mode,
                          double scr_star,
                          double z_gfm_pu);

    const std::vector<double>& scr_values() const { return scr_cache_; }
    const std::vector<double>& j_scr_values() const { return j_scr_cache_; }
    bool all_gfl_sufficient(double scr_star,
                            const std::vector<int>& ibr_online,
                            const std::vector<IbrMode>& ibr_mode) const;

private:
    long last_epoch_ = -1;
    std::vector<int> last_sg_online_;
    std::vector<int> last_ibr_online_;
    std::vector<IbrMode> last_ibr_mode_;
    std::vector<double> scr_cache_;
    std::vector<double> j_scr_cache_;
};

} // namespace gfl::obs

#endif // GFL_HYBRID_OBSERVERS_SCR_SCREENER_H
