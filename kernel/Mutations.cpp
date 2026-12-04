#include <Lattice/kernel/Mutations.hpp>

#include <algorithm>

namespace Lattice {

Mutations::GroupScope::GroupScope(Mutations *mutations, std::string label,
                                  std::string category, std::string coalesceKey)
    : mutations_(mutations), active_(mutations != nullptr) {
  if (active_)
    mutations_->beginGroup(std::move(label), std::move(category),
                           std::move(coalesceKey));
}

Mutations::GroupScope::GroupScope(GroupScope &&other) noexcept
    : mutations_(std::exchange(other.mutations_, nullptr)),
      active_(std::exchange(other.active_, false)) {}

Mutations::GroupScope &
Mutations::GroupScope::operator=(GroupScope &&other) noexcept {
  if (this == &other)
    return *this;
  commit();
  mutations_ = std::exchange(other.mutations_, nullptr);
  active_ = std::exchange(other.active_, false);
  return *this;
}

Mutations::GroupScope::~GroupScope() { commit(); }

void Mutations::GroupScope::commit() {
  if (!active_)
    return;
  active_ = false;
  if (mutations_)
    mutations_->commitGroup();
}

void Mutations::GroupScope::cancel() {
  if (!active_)
    return;
  active_ = false;
  if (mutations_)
    mutations_->cancelGroup();
}

Mutations::SuppressScope::SuppressScope(Mutations *mutations) noexcept
    : mutations_(mutations) {
  if (mutations_) {
    ++mutations_->suppressDepth_;
    mutations_->syncRecordingFlag();
  }
}

Mutations::SuppressScope::SuppressScope(SuppressScope &&other) noexcept
    : mutations_(std::exchange(other.mutations_, nullptr)) {}

Mutations::SuppressScope &
Mutations::SuppressScope::operator=(SuppressScope &&other) noexcept {
  if (this == &other)
    return *this;
  release();
  mutations_ = std::exchange(other.mutations_, nullptr);
  return *this;
}

Mutations::SuppressScope::~SuppressScope() { release(); }

void Mutations::SuppressScope::release() noexcept {
  if (!mutations_)
    return;
  if (mutations_->suppressDepth_ > 0)
    --mutations_->suppressDepth_;
  mutations_->syncRecordingFlag();
  mutations_ = nullptr;
}

uint64_t Mutations::observe(Observer callback) {
  const uint64_t token = nextObserver_++;
  observers_.push_back(
      {token, std::make_unique<Observer>(std::move(callback))});
  ++activeObservers_;
  syncRecordingFlag();
  return token;
}

void Mutations::unobserve(uint64_t token) {
  const auto it = std::ranges::find(observers_, token, &Observation::token);
  if (it == observers_.end())
    return;
  if (it->callback)
    --activeObservers_;
  if (notifying_ == 0) {
    observers_.erase(it);
    syncRecordingFlag();
    return;
  }
  unobserved_.push_back(std::move(it->callback));
  syncRecordingFlag();
}

void Mutations::emit(const MutationEvent &event) {
  if (!recording())
    return;
  ++notifying_;
  struct Done {
    Mutations &self;
    ~Done() {
      if (--self.notifying_ != 0 || self.unobserved_.empty())
        return;
      self.unobserved_.clear();
      std::erase_if(self.observers_,
                    [](const Observation &entry) { return !entry.callback; });
      self.syncRecordingFlag();
    }
  } done{*this};

  const size_t count = observers_.size();
  for (size_t i = 0; i < count; ++i)
    if (const Observer *callback = observers_[i].callback.get())
      (*callback)(event);
}

void Mutations::beginGroup(std::string label, std::string category,
                           std::string coalesceKey) {
  emit(GroupBegin{std::move(label), std::move(category),
                  std::move(coalesceKey)});
}

void Mutations::commitGroup() { emit(GroupCommit{}); }

void Mutations::cancelGroup() { emit(GroupCancel{}); }

void Mutations::record(CustomMutation mutation) {
  if (!recording())
    return;
  emit(MutationEvent{std::move(mutation)});
}

Mutations::GroupScope Mutations::group(std::string label, std::string category,
                                       std::string coalesceKey) {
  return GroupScope{this, std::move(label), std::move(category),
                    std::move(coalesceKey)};
}

Mutations::SuppressScope Mutations::suppress() noexcept {
  return SuppressScope{this};
}

void Mutations::bindRecordingFlag(bool *flag) noexcept {
  if (!flag)
    return;
  if (std::ranges::find(recordingFlags_, flag) == recordingFlags_.end())
    recordingFlags_.push_back(flag);
  *flag = recording();
}

void Mutations::syncRecordingFlag() noexcept {
  const bool active = recording();
  for (bool *flag : recordingFlags_)
    if (flag)
      *flag = active;
}

} // namespace Lattice
