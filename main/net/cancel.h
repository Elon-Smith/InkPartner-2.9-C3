#pragma once

namespace operation {
// The caller keeps context alive until the operation returns. Only the
// operation's owning task closes/releases its network handles.
struct Cancel {
  bool (*query)(void*) = nullptr;
  void* context = nullptr;
  bool requested() const { return query && query(context); }
};
enum class Result { Ok, Failed, Cancelled };
}  // namespace operation
