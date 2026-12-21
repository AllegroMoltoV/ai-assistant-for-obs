#include "session.h"
#include <algorithm>

#include "instructions.h"
#include "moderation.h"
#include "secrets.h"
#include "tool-definitions.h"

namespace aia {

namespace {

using nlohmann::json;

std::string error_json(const std::string &message)
{
	return json({{"status", "error"}, {"error", mask_secrets_in_text(message)}}).dump();
}

} // namespace

Session::Session(Transport &transport, ToolHost &host, ModelConfig config)
	: transport_(transport),
	  host_(host),
	  config_(std::move(config)),
	  tools_(build_tools_json())
{
	setup_identity_ = host_.setup_identity();
	set_locale(std::string());
}

void Session::set_locale(const std::string &locale)
{
	instructions_ = assistant_instructions() + "\n\n" + language_instruction(locale);
}

void Session::changed()
{
	if (on_changed_)
		on_changed_();
}

bool Session::sync_setup()
{
	if (state_ == SessionState::SwitchingSetup)
		return false;
	auto current = host_.setup_identity();
	if (current == setup_identity_)
		return true;
	setup_identity_ = current;
	++generation_;
	if (state_ == SessionState::Waiting || state_ == SessionState::CarryingOver)
		transport_.cancel();
	initializing_id_ = observing_id_ = 0;
	streaming_text_.clear();
	host_.clear_selections();
	for (const auto &p : proposals_.all()) {
		if (p.state != ProposalState::Pending)
			continue;
		proposals_.expire(p.id);
		conversation_.add_tool_result(p.call_id, "expired",
					      error_json("OBS setup changed. Read again before proposing changes."));
	}
	proposals_.discard_restore_data();
	needs_read_ = true;
	state_ = SessionState::Idle;
	const auto &display = conversation_.display();
	if (display.empty() || display.back().kind != DisplayEntry::Kind::Notice ||
	    display.back().text != "Setup.Invalidated")
		conversation_.add_notice("Setup.Invalidated");
	changed();
	return false;
}

void Session::send_user_message(const std::string &text)
{
	if (!sync_setup() || state_ != SessionState::Idle || text.empty() || conversation_.at_length_limit())
		return;
	conversation_.add_user_message(text);
	steps_ = 0;
	start_request();
}

void Session::start_request()
{
	if (steps_ >= kMaxStepsPerTurn) {
		conversation_.add_notice(kNoticeTooManySteps);
		state_ = SessionState::Idle;
		changed();
		return;
	}
	// 道具の往復の途中でも、上限の手前に達したら送らない。次の応答で上限を超えるのを防ぐ
	if (conversation_.at_length_limit()) {
		conversation_.add_notice(kNoticeLengthLimit);
		state_ = SessionState::Idle;
		changed();
		return;
	}
	++steps_;
	state_ = SessionState::Waiting;
	changed();
	check_then([this] {
		const int generation = generation_;
		const json request = build_request(config_, instructions_, tools_, conversation_.request_items());
		streaming_text_.clear();
		transport_.send_stream(
			request,
			[this, generation](const std::string &text) {
				if (generation != generation_)
					return;
				streaming_text_ += text;
				if (on_streaming_)
					on_streaming_();
			},
			[this, generation](long status, const json &body, const std::string &error) {
				if (generation != generation_ || !sync_setup())
					return;
				// 届いた文は応答の全体として履歴に入るため、途中の文は消す
				streaming_text_.clear();
				handle_response(status, body, error);
			});
	});
}

void Session::check_then(std::function<void()> next)
{
	const auto unchecked = conversation_.unchecked_items();
	if (unchecked.empty()) {
		next();
		return;
	}
	std::vector<std::string> texts;
	for (const auto &item : unchecked)
		texts.push_back(item.text);
	const int generation = generation_;
	transport_.send(Endpoint::Moderations, build_moderation_request(texts),
			[this, generation, unchecked, next](long status, const json &body, const std::string &error) {
				if (generation != generation_ || !sync_setup())
					return;
				const ModerationResult result = parse_moderation(status, body, unchecked.size());
				if (!result.ok) {
					conversation_.add_notice(kNoticeModerationFailed,
								 error.empty() ? std::to_string(status) : error);
					state_ = SessionState::Idle;
					changed();
					return;
				}
				for (size_t i = 0; i < unchecked.size(); ++i) {
					if (!result.flagged[i])
						continue;
					conversation_.withhold(unchecked[i].item_index);
					conversation_.add_notice(kNoticeWithheld);
				}
				conversation_.mark_all_checked();
				next();
			});
}

void Session::add_error_notice(long http_status, const ParsedResponse &parsed, const std::string &transport_error)
{
	if (!transport_error.empty() && http_status == 0) {
		conversation_.add_notice(kNoticeNetworkError, transport_error);
		return;
	}
	if (http_status == 401 || parsed.error_code == "invalid_api_key") {
		conversation_.add_notice(kNoticeInvalidKey);
		return;
	}
	std::string detail = std::to_string(http_status);
	if (!parsed.error_message.empty())
		detail += " " + parsed.error_message;
	conversation_.add_notice(kNoticeHttpError, detail);
}

void Session::handle_response(long http_status, const json &body, const std::string &transport_error)
{
	const ParsedResponse parsed = parse_response(http_status, body);
	if (!parsed.ok) {
		add_error_notice(http_status, parsed, transport_error);
		state_ = SessionState::Idle;
		changed();
		return;
	}

	conversation_.add_response(parsed);
	if (parsed.usage.input_tokens > 0)
		conversation_.set_last_input_tokens(parsed.usage.input_tokens);
	if (parsed.status == "incomplete" && parsed.incomplete_reason == "max_output_tokens")
		conversation_.add_notice(kNoticeIncomplete);
	else if (parsed.status == "incomplete")
		conversation_.add_notice(kNoticeIncompleteOther, parsed.incomplete_reason);
	else if (parsed.text.empty() && parsed.function_calls.empty())
		conversation_.add_notice(kNoticeEmptyReply);
	// いきなり上限に達したと感じさせないよう、段階ごとに一度だけ知らせる
	if (conversation_.take_length_notice(kLengthNoticeNearPercent)) {
		conversation_.take_length_notice(kLengthNoticeLongPercent);
		conversation_.add_notice(kNoticeLengthNear);
	} else if (conversation_.take_length_notice(kLengthNoticeLongPercent)) {
		conversation_.add_notice(kNoticeLengthLong);
	}

	const bool separate =
		parsed.function_calls.size() > 1 &&
		std::any_of(parsed.function_calls.begin(), parsed.function_calls.end(), [](const auto &call) {
			return call.name == kToolAction || call.name == kToolSetup || call.name == kToolScene ||
			       call.name == kToolBatch || call.name == kToolInspect;
		});
	// A write issued alongside a read cannot have used the read result.
	const bool refresh = needs_read_;
	for (const auto &call : parsed.function_calls) {
		auto *tool = find_function_tool(call.name);
		if (refresh && tool && tool->kind == ToolKind::Operation)
			conversation_.add_tool_result(call.call_id, call.name,
						      error_json("Setup changed. Read current OBS state first."));
		else if (separate)
			conversation_.add_tool_result(
				call.call_id, call.name,
				error_json("Submit inspection, action, scene, setup or batch alone."));
		else
			run_function_call(call);
	}

	continue_if_ready();
}

void Session::run_function_call(const FunctionCall &call)
{
	const FunctionToolInfo *tool = find_function_tool(call.name);
	if (!tool) {
		conversation_.add_tool_result(call.call_id, call.name, error_json("unknown tool"));
		return;
	}
	if (tool->kind == ToolKind::Read) {
		auto result = host_.run_read_tool(call.name, call.arguments);
		if (needs_read_ && (call.name == kToolGetObsStatus || call.name == kToolListScenesAndSources ||
				    call.name == kToolListSetups)) {
			auto data = json::parse(result, nullptr, false);
			if (data.is_object() && !data.contains("error") && !data.empty())
				needs_read_ = false;
		}
		conversation_.add_tool_result(call.call_id, call.name, result);
		return;
	}

	Parsed<Proposal> prepared;
	if (call.name == kToolAction) {
		auto action = parse_action(call.arguments);
		if (!action.ok) {
			conversation_.add_tool_result(call.call_id, call.name, error_json(action.error));
			return;
		}
		prepared = host_.prepare_action(action.value);
	} else if (call.name == kToolSetup) {
		auto args = json::parse(call.arguments, nullptr, false);
		auto valid = [&](const char *key) {
			if (!args.contains(key) || !args[key].is_string())
				return false;
			const auto &s = args[key].get_ref<const std::string &>();
			return s.find_first_not_of(" \r\n\t") != std::string::npos &&
			       s.find_first_of("\0\r\n", 0, 3) == std::string::npos;
		};
		if (!args.is_object() || args.size() != 3 || !valid("action") || !valid("name") || !valid("reason") ||
		    (args["action"] != "duplicate_profile" && args["action"] != "switch_profile" &&
		     args["action"] != "switch_collection")) {
			conversation_.add_tool_result(call.call_id, call.name,
						      error_json("Invalid setup operation or name."));
			return;
		}
		prepared = host_.prepare_setup(args["action"], args["name"], args["reason"]);
		if (prepared.ok && args["action"] != "switch_collection")
			prepared.value.profile_audio = ProfileAudio::Unverified;
	} else if (call.name == kToolChangeSettings) {
		auto request = parse_change_settings(call.arguments);
		if (!request.ok) {
			conversation_.add_tool_result(call.call_id, call.name, error_json(request.error));
			return;
		}
		if (request.value.restore_proposal_id) {
			const Proposal *original = proposals_.find(request.value.restore_proposal_id);
			if (!original || original->state != ProposalState::Applied ||
			    (original->tool != kToolChangeSettings && original->tool != kToolBatch) ||
			    !original->apply_data.contains("changes") || original->apply_data.at("changes").empty()) {
				conversation_.add_tool_result(
					call.call_id, call.name,
					error_json("no applied change with this ID in this conversation"));
				return;
			}
			request.value.restore_entries = original->apply_data.at("changes");
		}
		prepared = host_.prepare_change(request.value);
		prepared.value.reason = request.value.reason;
	} else if (call.name == kToolScene) {
		auto request = parse_scene_request(call.arguments);
		if (!request.ok) {
			conversation_.add_tool_result(call.call_id, call.name, error_json(request.error));
			return;
		}
		prepared = host_.prepare_scene(request.value);
	} else if (call.name == kToolInspect) {
		prepared = host_.prepare_inspection(nlohmann::json::parse(call.arguments, nullptr, false));
		if (prepared.ok && prepared.value.items.empty()) {
			conversation_.add_tool_result(call.call_id, call.name,
						      mask_secrets_in_json(prepared.value.apply_data).dump());
			return;
		}
	} else if (call.name == kToolBatch) {
		const auto request = parse_batch(call.arguments);
		if (!request.ok) {
			conversation_.add_tool_result(call.call_id, call.name, error_json(request.error));
			return;
		}
		prepared = host_.prepare_batch(request.value);
	} else if (call.name == kToolAddItem) {
		const auto request = parse_add_item(call.arguments);
		if (!request.ok) {
			conversation_.add_tool_result(call.call_id, call.name, error_json(request.error));
			return;
		}
		prepared = host_.prepare_add(request.value);
		prepared.value.reason = request.value.reason;
	} else if (call.name == kToolRemoveItem) {
		const auto request = parse_remove_item(call.arguments);
		if (!request.ok) {
			conversation_.add_tool_result(call.call_id, call.name, error_json(request.error));
			return;
		}
		prepared = host_.prepare_remove(request.value);
		prepared.value.reason = request.value.reason;
	} else {
		conversation_.add_tool_result(call.call_id, call.name, error_json("unsupported operation"));
		return;
	}
	if (!prepared.ok) {
		conversation_.add_tool_result(call.call_id, call.name, error_json(prepared.error));
		return;
	}
	prepared.value.call_id = call.call_id;
	prepared.value.tool = call.name;
	const int id = proposals_.add(std::move(prepared.value));
	conversation_.add_proposal_entry(id);
}

void Session::continue_if_ready()
{
	if (conversation_.has_pending_calls()) {
		state_ = SessionState::AwaitingApproval;
		changed();
		return;
	}
	// 直前の応答が道具を呼んでいたら、結果を渡して続ける。呼んでいなければ利用者の番
	const auto items = conversation_.request_items();
	const bool last_is_tool_output = !items.empty() && items.back().value("type", "") == "function_call_output";
	if (last_is_tool_output) {
		start_request();
		return;
	}
	state_ = SessionState::Idle;
	changed();
}

void Session::resolve_proposal(int proposal_id)
{
	const Proposal *proposal = proposals_.find(proposal_id);
	if (!proposal)
		return;
	conversation_.add_tool_result(proposal->call_id, proposal->tool, proposals_.tool_output(proposal_id));
	continue_if_ready();
}

void Session::inspect(int id, const std::vector<bool> &choices)
{
	const auto *p = proposals_.find(id);
	if (!sync_setup() || state_ != SessionState::AwaitingApproval || !p || p->tool != kToolInspect ||
	    p->state != ProposalState::Pending || choices.size() != p->items.size())
		return;
	if (std::none_of(choices.begin(), choices.end(), [](bool enabled) { return enabled; })) {
		reject(id);
		return;
	}
	nlohmann::json result;
	if (!host_.inspect(*p, choices, result)) {
		proposals_.mark_failed(id, "Inspection target changed.");
		resolve_proposal(id);
		return;
	}
	proposals_.mark_applied(id, choices);
	conversation_.add_tool_result(p->call_id, p->tool, mask_secrets_in_json(result).dump());
	continue_if_ready();
}

void Session::approve(int proposal_id, Approval approval)
{
	const Proposal *proposal = proposals_.find(proposal_id);
	if (!sync_setup() || state_ != SessionState::AwaitingApproval || !proposal ||
	    proposal->state != ProposalState::Pending)
		return;
	if (proposal->tool == kToolInspect)
		return;
	if (initializing_id_ && initializing_id_ != proposal_id)
		return;
	if (proposal->tool == kToolSetup) {
		// OBS frontend events and modal dialogs can re-enter the dock during dispatch.
		state_ = SessionState::SwitchingSetup;
		++generation_;
		host_.clear_selections();
		proposals_.discard_restore_data();
		needs_read_ = true;
		changed();
		std::string error;
		const bool applied = host_.apply(*proposal, error);
		setup_identity_ = host_.setup_identity();
		if (applied) {
			const auto audio = proposal->profile_audio == ProfileAudio::NotApplicable
						   ? ProfileAudio::NotApplicable
						   : host_.profile_audio();
			proposals_.mark_applied(proposal_id, {}, audio);
		} else
			proposals_.mark_failed(proposal_id, error);
		state_ = SessionState::Idle;
		resolve_proposal(proposal_id);
		return;
	}
	if (host_.awaiting_initialization(*proposal)) {
		if (!initializing_id_) {
			initializing_id_ = proposal_id;
			changed();
		}
		return;
	}
	initializing_id_ = 0;
	std::string error;
	// OBS can emit synchronous frontend callbacks while applying a scene switch.
	const bool scene = proposal->tool == kToolScene;
	if (scene)
		state_ = SessionState::ObservingScene;
	if (proposal->tool == kToolAction ? host_.arm_action(*proposal, approval, error)
					  : host_.apply(*proposal, error)) {
		if (scene) {
			observing_id_ = proposal_id;
			changed();
			return;
		}
		proposals_.mark_applied(proposal_id);
	} else {
		proposals_.mark_failed(proposal_id, error);
		conversation_.add_notice(kNoticeApplyFailed, error);
	}
	resolve_proposal(proposal_id);
}

void Session::resume_approval()
{
	if (!sync_setup())
		return;
	if (initializing_id_) {
		approve(initializing_id_);
		return;
	}
	if (state_ != SessionState::ObservingScene)
		return;
	auto *p = proposals_.find(observing_id_);
	std::string error;
	if (!p || !host_.scene_finished(*p, error))
		return;
	const int id = observing_id_;
	observing_id_ = 0;
	if (error.empty())
		proposals_.mark_applied(id);
	else {
		proposals_.mark_failed(id, error);
		conversation_.add_notice(kNoticeApplyFailed, error);
	}
	resolve_proposal(id);
}

void Session::reject(int proposal_id)
{
	const Proposal *proposal = proposals_.find(proposal_id);
	if (!sync_setup() || state_ != SessionState::AwaitingApproval || !proposal ||
	    proposal->state != ProposalState::Pending)
		return;
	if (initializing_id_ == proposal_id)
		initializing_id_ = 0;
	proposals_.mark_rejected(proposal_id);
	resolve_proposal(proposal_id);
}

void Session::carry_over()
{
	if (!sync_setup() || state_ != SessionState::Idle || !conversation_.can_carry_over())
		return;
	state_ = SessionState::CarryingOver;
	changed();
	check_then([this] {
		const int generation = generation_;
		const json request = conversation_.build_summary_request(config_, instructions_, tools_);
		transport_.send(Endpoint::Responses, request,
				[this, generation](long status, const json &body, const std::string &error) {
					if (generation != generation_ || !sync_setup())
						return;
					handle_summary(status, body, error);
				});
	});
}

void Session::handle_summary(long http_status, const json &body, const std::string &transport_error)
{
	const ParsedResponse parsed = parse_response(http_status, body);
	if (!parsed.ok || parsed.text.empty()) {
		if (parsed.ok)
			conversation_.add_notice(kNoticeCarryOverFailed);
		else
			add_error_notice(http_status, parsed, transport_error);
		state_ = SessionState::Idle;
		changed();
		return;
	}
	// 新しい会話は新しいセッションのため、実行の記録も消す
	host_.clear_selections();
	conversation_.start_with_summary(parsed.text);
	proposals_.clear();
	steps_ = 0;
	conversation_.add_notice(kNoticeCarriedOver);
	state_ = SessionState::Idle;
	changed();
}

void Session::cancel()
{
	if (state_ != SessionState::Waiting && state_ != SessionState::CarryingOver)
		return;
	++generation_;
	transport_.cancel();
	// 中止した回答の途中の文は履歴に残さない
	streaming_text_.clear();
	conversation_.add_notice(kNoticeCancelled);
	state_ = SessionState::Idle;
	changed();
}

void Session::clear()
{
	if (state_ == SessionState::SwitchingSetup)
		return;
	observing_id_ = 0;
	initializing_id_ = 0;
	++generation_;
	if (state_ == SessionState::Waiting || state_ == SessionState::CarryingOver)
		transport_.cancel();
	host_.clear_selections();
	conversation_.clear();
	streaming_text_.clear();
	proposals_.clear();
	steps_ = 0;
	state_ = SessionState::Idle;
	changed();
}

} // namespace aia
