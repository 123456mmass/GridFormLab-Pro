#ifndef GFL_HYBRID_ENGINE_TELEMETRY_WRITER_H
#define GFL_HYBRID_ENGINE_TELEMETRY_WRITER_H

#include "gfl_hybrid/config.h"
#include "devices/device_registry.h"
#include "engine/state_transaction.h"

#include <cstdio>
#include <string>
#include <vector>

namespace gfl::engine {

struct TrajectoryBuffer {
    std::vector<double> t_s;
    std::vector<long long> sample_idx;

    int n_bus = 0;
    int n_sg = 0;
    int n_ibr = 0;

    // Flat row-major buffers [row * n_sg + k], [row * n_bus + b], [row * n_ibr + q]
    std::vector<double> sg_delta;
    std::vector<double> sg_omega;
    std::vector<int> sg_online;
    std::vector<double> bus_v_mag;
    std::vector<double> bus_v_ang_rad;
    std::vector<double> ibr_id;
    std::vector<double> ibr_iq;
    std::vector<double> ibr_vdc;
    std::vector<double> ibr_idc;
    std::vector<double> ibr_wpll;
    std::vector<double> ibr_wvsg;
    std::vector<double> ibr_angle;
    std::vector<int> ibr_online;
    std::vector<int> ibr_mode;

    std::vector<double> f_sys_hz;
    std::vector<double> rocof_hz_s;
    std::vector<double> v_min_pu;
    std::vector<int> q_fail;

    void clear(int nb, int nsg, int nibr);
    size_t num_rows() const { return t_s.size(); }
};

class TelemetryWriter {
public:
    TelemetryWriter() = default;
    ~TelemetryWriter();

    bool open_outputs(const std::string& out_dir,
                      const StudyConfig& cfg,
                      const net::NetworkModel& net,
                      const dev::DeviceRuntimeAllocation& alloc,
                      bool has_kundur6,
                      std::string& err_out);

    void record_row(long long step_idx,
                    const net::NetworkModel& net,
                    const dev::DeviceRuntimeAllocation& alloc,
                    const EngineMutableState& st,
                    const StudyConfig& cfg,
                    bool has_kundur6);

    bool finalize_outputs(const StudyConfig& cfg,
                          const dev::DeviceRuntimeAllocation& alloc,
                          const EngineMutableState& st,
                          bool converged,
                          std::string& err_out);

    const TrajectoryBuffer& buffer() const { return buf_; }
    void close_files();

private:
    std::string out_dir_;
    std::FILE* traj_fp_ = nullptr;
    std::FILE* mode_fp_ = nullptr;
    std::FILE* sev_fp_ = nullptr;
    TrajectoryBuffer buf_;
};

} // namespace gfl::engine

#endif // GFL_HYBRID_ENGINE_TELEMETRY_WRITER_H
