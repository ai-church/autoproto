//
// Copyright Aliaksei Levin (levlam@telegram.org), Arseny Smirnov (arseny30@gmail.com) 2014-2026
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
#pragma once

#include "td/telegram/net/NetQuery.h"

#include "td/actor/actor.h"

#include "td/utils/common.h"
#include "td/utils/FlatHashMap.h"
#include "td/utils/Promise.h"

#include <functional>
#include <utility>

namespace td {

// autoproto has no application that could answer app verification or reCAPTCHA with a token,
// so both are answered at once with 400 VERIFICATION_REQUIRED and 400 RECAPTCHA_REQUIRED
class NetQueryVerifier final : public Actor {
 public:
  using AnswerCallback = std::function<void(NetQueryPtr)>;

  // answer_callback receives every answered query; by default they go back to the NetQueryDispatcher
  explicit NetQueryVerifier(ActorShared<> parent, AnswerCallback answer_callback = AnswerCallback())
      : parent_(std::move(parent)), answer_callback_(std::move(answer_callback)) {
  }

  void verify(NetQueryPtr query, string nonce);

  void check_recaptcha(NetQueryPtr query, string action, string recaptcha_key_id);

  void set_verification_token(int64 query_id, string &&token, Promise<Unit> &&promise);

  size_t get_waiting_query_count() const {
    return queries_.size();
  }

 private:
  void answer(NetQueryPtr query);

  void tear_down() final;

  ActorShared<> parent_;
  AnswerCallback answer_callback_;

  struct Query {
    enum class Type : int32 { Verification, Recaptcha };
    Type type_ = Type::Verification;
    string nonce_or_action_;
  };

  FlatHashMap<int64, std::pair<NetQueryPtr, Query>> queries_;
};

}  // namespace td
