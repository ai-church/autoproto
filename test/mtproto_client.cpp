//
// Copyright Aliaksei Levin (levlam@telegram.org), Arseny Smirnov (arseny30@gmail.com) 2014-2026
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
// Offline tests of the public client: it runs with use_network = false, so it
// never connects, and of the authorization states.
//
#include "mtproto/Client.h"

#include "td/telegram/AuthManager.h"
#include "td/telegram/telegram_api.h"

#include "td/actor/actor.h"

#include "td/utils/common.h"
#include "td/utils/Time.h"
#include "td/utils/tests.h"

#include <utility>

TEST(MtprotoClient, tick_repeats_and_stop_ends_run) {
  mtproto::Client::Options options;
  options.api_id = 1;
  options.api_hash = "0";
  options.use_network = false;
  auto client = mtproto::Client::create(std::move(options));

  int ticks = 0;
  bool answered = false;
  td::string answer_error;
  client->on_tick(0.05, [&] {
    ticks++;
    if (ticks == 1) {
      // send() is allowed on a tick; with no network the request is answered only when run() ends
      client->send(td::telegram_api::make_object<td::telegram_api::help_getConfig>(),
                   [&](td::Result<td::telegram_api::object_ptr<td::telegram_api::config>> result) {
                     answered = true;
                     if (result.is_error()) {
                       answer_error = result.error().message().str();
                     }
                   });
    }
    if (ticks == 5) {
      client->stop();
    }
  });

  auto start = td::Time::now();
  client->run();
  auto elapsed = td::Time::now() - start;

  ASSERT_EQ(5, ticks);
  // five ticks of 0.05 s; an idle run() without ticks would wait 10 s per round
  ASSERT_TRUE(elapsed < 3.0);
  // a request still in flight when run() ends gets an error, never a result
  ASSERT_TRUE(answered);
  ASSERT_TRUE(!answer_error.empty());
  ASSERT_TRUE(client->export_session().empty());
}

TEST(AuthManager, logged_out_after_ok) {
  td::AuthManager auth_manager(1, "0", td::ActorShared<>());
  td::vector<std::pair<td::AuthManager::AuthState, td::string>> states;
  auth_manager.set_auth_state_callback(
      [&](td::AuthManager::AuthState state, const td::string &info) { states.emplace_back(state, info); });

  // lost before it was ever valid: nothing to tell
  auth_manager.on_authorization_lost("before");
  ASSERT_EQ(0u, states.size());

  auth_manager.set_authorized();
  auth_manager.on_authorization_lost("Main authorization key is invalid");
  auth_manager.on_authorization_lost("again");
  ASSERT_EQ(2u, states.size());
  ASSERT_TRUE(states[0].first == td::AuthManager::AuthState::Ok);
  ASSERT_TRUE(states[1].first == td::AuthManager::AuthState::LoggedOut);
  ASSERT_EQ(5, static_cast<int>(states[1].first));
  ASSERT_STREQ("Main authorization key is invalid", states[1].second);
  ASSERT_TRUE(!auth_manager.is_authorized());
}
