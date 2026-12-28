#pragma once

#if defined(CORE_ENABLE_TRACY)
  #include <tracy/Tracy.hpp>
  #define CORE_ZONE_SCOPED() ZoneScoped
  #define CORE_ZONE_SCOPED_N(name) ZoneScopedN(name)
  #define CORE_FRAME_MARK() FrameMark
#else
  #define CORE_ZONE_SCOPED() ((void)0)
  #define CORE_ZONE_SCOPED_N(name) ((void)0)
  #define CORE_FRAME_MARK() ((void)0)
#endif
