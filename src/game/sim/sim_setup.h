#pragma once

namespace runtime
{
class ISimSetup;
}

namespace bof3
{

[[nodiscard]] runtime::ISimSetup* SimSetupAdapter();
#ifndef NDEBUG
[[nodiscard]] bool QueueStagePreview(int area, int encounter);
void PrepareSimPreview();
void ObserveSimPreview();
#endif

}
