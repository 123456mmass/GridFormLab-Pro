#ifndef GFL_HYBRID_ENGINE_STUDY_LOADER_H
#define GFL_HYBRID_ENGINE_STUDY_LOADER_H

#include "gfl_hybrid/config.h"

#include <string>

namespace gfl::engine {

bool load_study_config_from_json_string(const std::string& json_text,
                                        StudyConfig& out,
                                        std::string& err_out);

bool load_study_config_from_json_file(const std::string& path,
                                      StudyConfig& out,
                                      std::string& err_out);

} // namespace gfl::engine

#endif // GFL_HYBRID_ENGINE_STUDY_LOADER_H
