#pragma once

namespace engine
{
class DiskWorker;
struct Options;
struct Settings;
bool InstallTextures(const Options& options, const Settings* settings = nullptr,
                     DiskWorker* worker = nullptr);
}
