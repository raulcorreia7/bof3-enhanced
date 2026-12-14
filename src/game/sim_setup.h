#pragma once

namespace machine
{
class ISimSetup;
}

namespace game
{

[[nodiscard]] machine::ISimSetup* SimSetupAdapter();

}
