#if defined(LIBREMIDI_PIPEWIRE)

  #if !defined(LIBREMIDI_HEADER_ONLY)
    #include <libremidi/backends/linux/pipewire/context.hpp>
  #endif

  #include <mutex>

namespace libremidi::pipewire
{

LIBREMIDI_INLINE
std::shared_ptr<context> shared_context(context::config cfg) noexcept
{
  static std::mutex mtx;
  static std::weak_ptr<context> weak;

  std::lock_guard lock{mtx};
  if (auto p = weak.lock())
  {
    if (p->ok())
      return context::make_shared_holder(std::move(p));

    // Never rebuilt in place: whoever still holds it may have ports, streams
    // or proxies on its core and its loop, which reconnect() would free. The
    // old context lives until its last holder lets it go.
    weak.reset();
  }

  auto inst = shared_instance();
  if (!inst)
    return {};

  auto ctx = context::make(std::move(inst), cfg);
  if (!ctx)
    return {};
  weak = ctx;
  return context::make_shared_holder(std::move(ctx));
}

}

#endif
