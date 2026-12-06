#pragma once
#include "xmx/host.hpp"
#include "../runtime_layout.h"
#include "../sha256_util.h"
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>
using Microsoft::WRL::ComPtr;
static void logEvent(const char* stage, const std::string& fields = "") {
  xess_mod::WriteLog(stage, fields);
}
