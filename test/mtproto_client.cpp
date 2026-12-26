//
// Copyright Aliaksei Levin (levlam@telegram.org), Arseny Smirnov (arseny30@gmail.com) 2014-2026
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
// Offline tests of the public client: it runs with use_network = false, so it
// never connects, and of the authorization states of an offline MtprotoClient.
//
#include "mtproto/Client.h"

#include "td/telegram/AuthManager.h"
#include "td/telegram/Global.h"
#include "td/telegram/MtprotoClient.h"
#include "td/telegram/telegram_api.h"

#include "td/actor/actor.h"
#include "td/actor/ConcurrentScheduler.h"

#include "td/utils/buffer.h"
#include "td/utils/common.h"
#include "td/utils/Slice.h"
#include "td/utils/Time.h"
#include "td/utils/tl_parsers.h"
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

TEST(MtprotoClient, logged_out_after_ok) {
  // extra threads, as in Client::run: GenAuthKeyActor keeps a thread-local semaphore, so a second client on the same
  // thread as the first would use the first one's destroyed actor
  td::ConcurrentScheduler scheduler(3);
  td::MtprotoClient::Options options;
  options.api_id = 1;
  options.api_hash = "0";
  options.use_network = false;
  auto actor = scheduler.create_actor_unsafe<td::MtprotoClient>(0, "MtprotoClient", std::move(options));
  auto *client = actor.get_actor_unsafe();

  td::vector<std::pair<int, td::string>> states;
  client->set_auth_state_callback([&](int state, const td::string &info) { states.emplace_back(state, info); });
  int ticks = 0;
  client->set_tick_handler(0.01, [&, client] {
    ticks++;
    if (ticks == 1) {
      // lost before it was ever valid: nothing to tell
      td::G()->log_out("before");
    } else if (ticks == 2) {
      client->auth_manager()->set_authorized();
      // what Session and DcAuthManager call when the key is refused
      td::G()->log_out("Main authorization key is invalid");
      td::G()->log_out("again");
    } else if (ticks == 5) {
      td::Scheduler::instance()->finish();
    }
  });

  scheduler.start();
  while (scheduler.run_main(10)) {
  }
  scheduler.finish();

  ASSERT_EQ(5, ticks);
  ASSERT_EQ(2u, states.size());
  ASSERT_EQ(2, states[0].first);
  ASSERT_EQ(5, states[1].first);
  ASSERT_STREQ("Main authorization key is invalid", states[1].second);
}

namespace {

// updateShort with an update that has no fields, as it comes from the server
td::tl_object_ptr<td::telegram_api::Updates> short_update(td::int32 update_id) {
  td::int32 data[3] = {td::telegram_api::updateShort::ID, update_id, 1800000000};
  td::BufferSlice bytes(td::Slice(reinterpret_cast<const char *>(data), sizeof(data)));
  td::TlBufferParser parser(&bytes);
  auto updates = td::telegram_api::Updates::fetch(parser);
  parser.fetch_end();
  CHECK(parser.get_error() == nullptr);
  return updates;
}

}  // namespace

TEST(MtprotoClient, update_login_token_goes_to_the_sign_in_before_authorization) {
  td::ConcurrentScheduler scheduler(3);
  td::MtprotoClient::Options options;
  options.api_id = 1;
  options.api_hash = "0";
  options.use_network = false;
  options.qr_login = true;  // the first export stays on its way: there is no network
  auto actor = scheduler.create_actor_unsafe<td::MtprotoClient>(0, "MtprotoClient", std::move(options));
  auto *client = actor.get_actor_unsafe();

  td::vector<td::int32> handled;
  client->set_update_handler([&](td::tl_object_ptr<td::telegram_api::Updates> updates) {
    if (updates != nullptr && updates->get_id() == td::telegram_api::updateShort::ID) {
      handled.push_back(static_cast<const td::telegram_api::updateShort &>(*updates).update_->get_id());
    } else {
      handled.push_back(updates == nullptr ? 0 : updates->get_id());
    }
  });
  int ticks = 0;
  client->set_tick_handler(0.01, [&, client] {
    ticks++;
    if (ticks == 1) {
      // before authorization: updateLoginToken is the sign-in's, any other update the application's
      client->on_update(short_update(td::telegram_api::updateLoginToken::ID), 0);
      client->on_update(short_update(td::telegram_api::updateConfig::ID), 0);
    } else if (ticks == 2) {
      // after it: passed on like any other update
      client->auth_manager()->set_authorized();
      client->on_update(short_update(td::telegram_api::updateLoginToken::ID), 0);
    } else if (ticks == 4) {
      td::Scheduler::instance()->finish();
    }
  });

  scheduler.start();
  while (scheduler.run_main(10)) {
  }
  scheduler.finish();

  ASSERT_EQ(4, ticks);
  ASSERT_EQ(2u, handled.size());
  ASSERT_EQ(td::telegram_api::updateConfig::ID, handled[0]);
  ASSERT_EQ(td::telegram_api::updateLoginToken::ID, handled[1]);
}
