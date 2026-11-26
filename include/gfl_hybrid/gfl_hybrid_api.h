#ifndef GFL_HYBRID_API_H
#define GFL_HYBRID_API_H

#include "gfl_hybrid/types.h"

#ifdef __cplusplus
extern "C" {
#endif

// Thread-local error string buffer from last failing C API call.
GFL_HYBRID_API const char* gfl_hybrid_last_error(void);

// Metadata queries (return newly allocated NUL-terminated JSON string; free with gfl_hybrid_free_string).
GFL_HYBRID_API char* gfl_hybrid_list_solvers_json(void);
GFL_HYBRID_API char* gfl_hybrid_list_methods_json(void);
GFL_HYBRID_API void gfl_hybrid_free_string(char* ptr);

// One-shot stateless runners (files on disk). Returns GFL Status (0 = OK).
GFL_HYBRID_API int gfl_hybrid_solve_pf_json(const char* network_json_path,
                                            const char* pf_config_json,
                                            char** out_json);

GFL_HYBRID_API int gfl_hybrid_run_study_json(const char* network_json_path,
                                             const char* devices_json_path,
                                             const char* study_json_path,
                                             const char* out_dir,
                                             char** summary_json_out);

GFL_HYBRID_API int gfl_hybrid_run_gfm_ratio_json(const char* network_json_path,
                                                 const char* devices_json_path,
                                                 const char* study_json_path,
                                                 const char* out_dir,
                                                 char** report_json_out);

// Stateful Step-API handle for Python Step-by-Step controllers & external research methods.
typedef struct GflSessionHandle GflSessionHandle;

GFL_HYBRID_API GflSessionHandle* gfl_session_create(const char* network_json_path,
                                                    const char* devices_json_path,
                                                    const char* study_json_path,
                                                    const char* out_dir);

GFL_HYBRID_API void gfl_session_destroy(GflSessionHandle* sess);

GFL_HYBRID_API int gfl_session_step(GflSessionHandle* sess, double dt_override_s);
GFL_HYBRID_API int gfl_session_run_to(GflSessionHandle* sess, double t_end_s);
GFL_HYBRID_API int gfl_session_finalize(GflSessionHandle* sess);

GFL_HYBRID_API int gfl_session_apply_event_json(GflSessionHandle* sess, const char* event_json);
GFL_HYBRID_API int gfl_session_switch_ibr(GflSessionHandle* sess,
                                          int ibr_index,
                                          int target_mode,
                                          double tol,
                                          const char* evidence);
GFL_HYBRID_API int gfl_session_close_sg(GflSessionHandle* sess,
                                        int sg_index,
                                        double p_ref_frac,
                                        const char* reason);
GFL_HYBRID_API int gfl_session_set_ibr_ref(GflSessionHandle* sess,
                                           int ibr_index,
                                           double p_ref_pu,
                                           double q_ref_pu,
                                           double dw_ref_pu);
GFL_HYBRID_API int gfl_session_set_sg_ref(GflSessionHandle* sess,
                                          int sg_index,
                                          double p_ref_sys_pu,
                                          double external_trim_sys_pu);

GFL_HYBRID_API char* gfl_session_snapshot_json(GflSessionHandle* sess);
GFL_HYBRID_API char* gfl_session_evaluate_sssa_json(GflSessionHandle* sess,
                                                    const int* gfm_indices,
                                                    int n_gfm,
                                                    int solve_equil,
                                                    int continuation,
                                                    double zeta_min_target);
GFL_HYBRID_API char* gfl_session_export_state_matrix_json(GflSessionHandle* sess,
                                                          const int* gfm_indices,
                                                          int n_gfm,
                                                          int solve_equil,
                                                          int continuation);
GFL_HYBRID_API double gfl_session_time(GflSessionHandle* sess);
GFL_HYBRID_API int gfl_session_converged(GflSessionHandle* sess);
GFL_HYBRID_API int gfl_session_halted(GflSessionHandle* sess);

#ifdef __cplusplus
}
#endif

#endif // GFL_HYBRID_API_H
