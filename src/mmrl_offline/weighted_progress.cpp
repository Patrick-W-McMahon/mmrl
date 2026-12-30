// weighted_progress.cpp: implementation of weighted_progress.hpp. C++17.
// Offline arithmetic; no transport or media I/O.
#include "mmrl_offline/weighted_progress.hpp"

#include <array>

#include "mmrl_offline/checked_math.hpp"

namespace mmrl_offline {
namespace {

struct Wide {
  // 64 denominators of < 2^64 plus at most a 64-bit weighted
  // numerator bound. 132 base-2^32 limbs = 4224 bits > 4160.
  std::array<std::uint32_t, 132> digits{};
  explicit Wide(std::uint32_t n=0) noexcept { digits[0]=n; }
};

bool add_wide(Wide& a,const Wide& b) noexcept {
  std::uint64_t carry=0;
  for(std::size_t i=0;i<a.digits.size();++i) {
    const std::uint64_t v=std::uint64_t(a.digits[i])+b.digits[i]+carry;
    a.digits[i]=static_cast<std::uint32_t>(v);carry=v>>32;
  }
  return carry==0;
}
bool multiply_word(Wide& a,std::uint32_t b) noexcept {
  std::uint64_t carry=0;
  for(auto& d:a.digits) {
    const std::uint64_t v=std::uint64_t(d)*b+carry;
    d=static_cast<std::uint32_t>(v);carry=v>>32;
  }
  return carry==0;
}
bool multiply_wide(Wide& a,std::uint64_t b) noexcept {
  const auto lo=static_cast<std::uint32_t>(b),hi=static_cast<std::uint32_t>(b>>32);
  Wide high=a;
  if(!multiply_word(a,lo))return false;
  if(hi==0)return true;
  if(!multiply_word(high,hi)||high.digits.back()!=0)return false;
  for(std::size_t i=high.digits.size()-1;i>0;--i)high.digits[i]=high.digits[i-1];
  high.digits[0]=0;
  return add_wide(a,high);
}
bool less_than(const Wide& a,const Wide& b) noexcept {
  for(std::size_t i=a.digits.size();i>0;--i) {
    if(a.digits[i-1]!=b.digits[i-1])return a.digits[i-1]<b.digits[i-1];
  }
  return false;
}

} // namespace


const char* progress_status_name(ProgressStatus s) noexcept {
  switch (s) {
    case ProgressStatus::Ok: return "Ok";
    case ProgressStatus::InvalidArgument: return "InvalidArgument";
    case ProgressStatus::DuplicateTask: return "DuplicateTask";
    case ProgressStatus::UnknownTask: return "UnknownTask";
    case ProgressStatus::CapacityExceeded: return "CapacityExceeded";
    case ProgressStatus::Regression: return "Regression";
    case ProgressStatus::ExceedsTotal: return "ExceedsTotal";
    case ProgressStatus::TotalAlreadyKnown: return "TotalAlreadyKnown";
    case ProgressStatus::AlreadyFinished: return "AlreadyFinished";
    case ProgressStatus::Overflow: return "Overflow";
  }
  return "?";
}

ProgressStatus WeightedProgress::refuse(ProgressStatus s) noexcept {
  saturating_increment(&refused_);
  return s;
}

WeightedProgress::Task* WeightedProgress::find(std::uint32_t id) noexcept {
  for (std::size_t i = 0; i < count_; ++i)
    if (tasks_[i].id == id) return &tasks_[i];
  return nullptr;
}

const WeightedProgress::Task* WeightedProgress::find(std::uint32_t id) const noexcept {
  for (std::size_t i = 0; i < count_; ++i)
    if (tasks_[i].id == id) return &tasks_[i];
  return nullptr;
}

std::uint64_t WeightedProgress::permille_of(const Task& t) noexcept {
  if (t.finished) return kPermilleFull;
  if (!t.total_known) return 0;
  std::uint64_t p = 0;
  // done <= total, so the quotient is at most 1000 and always fits.
  if (!mul_div_floor(t.done, kPermilleFull, t.total, &p)) return 0;
  // An unfinished task never reports full, so 100% means finish() was called.
  return p >= kPermilleFull ? kPermilleFull - 1 : p;
}

ProgressStatus WeightedProgress::add_task(std::uint32_t id, std::uint64_t weight, bool total_known,
                                          std::uint64_t total) noexcept {
  if (weight == 0 || (total_known && total == 0)) return refuse(ProgressStatus::InvalidArgument);
  if (find(id) != nullptr) return refuse(ProgressStatus::DuplicateTask);
  if (count_ == kMaxProgressTasks) return refuse(ProgressStatus::CapacityExceeded);
  std::uint64_t new_weight = 0;
  if (!checked_add(total_weight_, weight, &new_weight)) return refuse(ProgressStatus::Overflow);
  // Keep weight * 1000 representable so snapshot() can never overflow on it.
  std::uint64_t scaled = 0;
  if (!checked_mul(new_weight, kPermilleFull, &scaled)) return refuse(ProgressStatus::Overflow);
  Task& t = tasks_[count_];
  t = Task{};
  t.id = id;
  t.weight = weight;
  t.total_known = total_known;
  t.total = total_known ? total : 0;
  ++count_;
  total_weight_ = new_weight;
  return ProgressStatus::Ok;
}

ProgressStatus WeightedProgress::update(std::uint32_t id, std::uint64_t done) noexcept {
  Task* t = find(id);
  if (t == nullptr) return refuse(ProgressStatus::UnknownTask);
  if (t->finished) return refuse(ProgressStatus::AlreadyFinished);
  if (done < t->done) return refuse(ProgressStatus::Regression);
  if (t->total_known && done > t->total) return refuse(ProgressStatus::ExceedsTotal);
  t->done = done;
  return ProgressStatus::Ok;
}

ProgressStatus WeightedProgress::set_total(std::uint32_t id, std::uint64_t total) noexcept {
  Task* t = find(id);
  if (t == nullptr) return refuse(ProgressStatus::UnknownTask);
  if (t->finished) return refuse(ProgressStatus::AlreadyFinished);
  if (t->total_known) return refuse(ProgressStatus::TotalAlreadyKnown);
  if (total == 0) return refuse(ProgressStatus::InvalidArgument);
  if (total < t->done) return refuse(ProgressStatus::ExceedsTotal);
  t->total_known = true;
  t->total = total;
  return ProgressStatus::Ok;
}

ProgressStatus WeightedProgress::finish(std::uint32_t id) noexcept {
  Task* t = find(id);
  if (t == nullptr) return refuse(ProgressStatus::UnknownTask);
  if (t->finished) return refuse(ProgressStatus::AlreadyFinished);
  t->finished = true;
  return ProgressStatus::Ok;
}

ProgressStatus WeightedProgress::task_permille(std::uint32_t id, std::uint64_t* out) const noexcept {
  if (out == nullptr) return ProgressStatus::InvalidArgument;
  const Task* t = find(id);
  if (t == nullptr) return ProgressStatus::UnknownTask;
  *out = permille_of(*t);
  return ProgressStatus::Ok;
}

ProgressStatus WeightedProgress::snapshot(ProgressSnapshot* out) const noexcept {
  if (out == nullptr) return ProgressStatus::InvalidArgument;
  ProgressSnapshot s;
  s.tasks = count_;
  s.total_weight = total_weight_;
  // Maintain exact non-negative rational weighted permille N/D. Unknown
  // contributions are zero. Unfinished known tasks are capped at 999.
  Wide numerator,denominator(1);
  for (std::size_t i = 0; i < count_; ++i) {
    const Task& t = tasks_[i];
    if (t.finished) ++s.finished;
    else if (!t.total_known) ++s.unknown_open;
    if (!t.finished && !t.total_known) continue;
    Wide term=denominator;
    std::uint64_t d=1;
    const auto coarse=permille_of(t);
    if (!multiply_wide(term,t.weight))return ProgressStatus::Overflow;
    if(t.finished || coarse>=kPermilleFull-1) {
      if(!multiply_wide(term,coarse))return ProgressStatus::Overflow;
    } else {
      d=t.total;
      if(!multiply_wide(term,t.done)||!multiply_wide(term,kPermilleFull))
        return ProgressStatus::Overflow;
    }
    if(!multiply_wide(numerator,d)||!add_wide(numerator,term)||
       !multiply_wide(denominator,d))return ProgressStatus::Overflow;
  }
  if(total_weight_!=0) {
    // Exact floor N/(D*total_weight), quotient in [0,1000].
    if(!multiply_wide(denominator,total_weight_))return ProgressStatus::Overflow;
    std::uint64_t low=0,high=kPermilleFull;
    while(low<high) {
      const auto mid=low+(high-low+1)/2;
      Wide bound=denominator;
      if(!multiply_wide(bound,mid))return ProgressStatus::Overflow;
      if(less_than(numerator,bound))high=mid-1;else low=mid;
    }
    s.permille=low;
  }
  s.determinate = (s.unknown_open == 0);
  s.complete = (count_ != 0 && s.finished == count_);
  *out = s;
  return ProgressStatus::Ok;
}

}  // namespace mmrl_offline
