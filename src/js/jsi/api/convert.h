#pragma once
#include "quickjs_i.h"
#include <string>
#include <nlohmann/json.hpp>

std::string serialize_value(JSIContext* ctx, JSIValueConst val, int depth = 0);
nlohmann::json json_from_jsi(JSIContext* ctx, JSIValueConst val);
JSIValue json_to_jsi(JSIContext* ctx, const nlohmann::json& j);
void print_exception(JSIContext* ctx);
