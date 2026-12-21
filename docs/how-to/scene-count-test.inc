// Include immediately before test_session_read_tool_loop in tests/core-tests.cpp in the get_scene_count example.
void test_scene_count_requests()
{
	struct Host : FakeHost {
		std::string run_read_tool(const std::string &name, const std::string &) override
		{
			read_calls.push_back(name);
			if (name == "get_scene_count")
				return R"({"count":2})";
			CHECK(name == kToolListScenesAndSources);
			return R"({"scenes":[{"name":"SceneCanaryA18"},{"name":"SceneCanaryB18"}]})";
		}
	};
	auto check_names = [](const json &body, const char *expected) {
		const auto text = body.dump();
		std::string found;
		if (contains_word(text, "SceneCanaryA18"))
			found += "A";
		if (contains_word(text, "SceneCanaryB18"))
			found += "B";
		CHECK(found == expected);
	};

	enum Context { Clean, History, Explicit };
	for (auto context : {Clean, History, Explicit}) {
		for (auto tool : {"get_scene_count", kToolListScenesAndSources}) {
			FakeTransport transport;
			Host host;
			Session session(transport, host);
			auto ask = [&](const char *id, const char *name, const char *question) {
				const auto args = std::string(name) == "get_scene_count" ? "{}" : R"({"offset":null})";
				transport.replies.push_back({200, FakeTransport::call_body(id, name, args), ""});
				transport.replies.push_back({200, FakeTransport::text_body("2"), ""});
				session.send_user_message(question);
				CHECK(session.state() == SessionState::Idle);
			};
			if (context == History) {
				ask("prior", kToolListScenesAndSources, "List scenes");
				CHECK(transport.moderation_requests.size() == 2 && transport.requests.size() == 2);
				if (transport.moderation_requests.size() != 2 || transport.requests.size() != 2)
					continue;
				check_names(transport.moderation_requests.at(1), "AB");
				check_names(transport.requests.at(1), "AB");
			}
			const size_t first = context == History ? 2 : 0;
			ask("now", tool,
			    context == Explicit ? "Count scenes including SceneCanaryA18" : "Count scenes");
			CHECK(transport.requests.size() == first + 2);
			CHECK(transport.moderation_requests.size() == first + 2);
			CHECK(host.read_calls.size() == (context == History ? 2u : 1u));
			CHECK(!host.read_calls.empty() && host.read_calls.back() == tool);
			if (transport.requests.size() != first + 2 || transport.moderation_requests.size() != first + 2)
				continue;
			const bool list = std::string(tool) == kToolListScenesAndSources;
			const char *question = context == Explicit ? "A" : "";
			const char *prior = context == History ? "AB" : question;
			const auto &after = transport.requests.at(first + 1);
			const auto &output = last_input_item(after).at("output");
			CHECK(last_input_item(after).at("call_id") == "now");
			if (!list)
				CHECK(json::parse(output.get<std::string>()) == json({{"count", 2}}));
			check_names(output, list ? "AB" : "");
			check_names(transport.moderation_requests.at(first), question);
			check_names(transport.requests.at(first), prior);
			check_names(transport.moderation_requests.at(first + 1), list ? "AB" : "");
			check_names(after, list ? "AB" : prior);
		}
	}
}
