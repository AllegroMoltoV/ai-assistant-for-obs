#include "proposals.h"
#include "tool-definitions.h"
#include "secrets.h"

#include <algorithm>

namespace aia {

ChangeDecision decide_change(const Change &change, const OutputActivity &activity, OutputMode mode,
			     const std::string &old_value, const std::string &new_value)
{
	if (change.target != ChangeTarget::OutputSetting && change.target != ChangeTarget::VideoSetting)
		return ChangeDecision::Allowed;
	// 稼働中の判定を先に行う。稼働中は案内の項目でも書き換えないため、どちらでも結果は書き換えないことになる
	if (activity.any())
		return ChangeDecision::BlockedWhileActive;
	if (change.target == ChangeTarget::VideoSetting && !is_video_setting_key(change.key))
		return ChangeDecision::GuideOnly;
	if (classify_output_setting(mode, change.key, old_value, new_value) == OutputSettingClass::GuideOnly)
		return ChangeDecision::GuideOnly;
	return ChangeDecision::Allowed;
}

bool changes_audio_immediately(ChangeTarget target)
{
	switch (target) {
	case ChangeTarget::SourceSetting:
	case ChangeTarget::FilterSetting:
	case ChangeTarget::FilterEnabled:
	case ChangeTarget::SourceVisibility:
	case ChangeTarget::AudioMute:
	case ChangeTarget::AudioVolumeDb:
	case ChangeTarget::AudioMonitoring:
	case ChangeTarget::AudioSyncOffsetMs:
	case ChangeTarget::AudioTracks:
		return true;
	default:
		return false;
	}
}

bool changes_audio_immediately(AddKind kind)
{
	return kind == AddKind::BrowserSource || kind == AddKind::NoiseSuppression || kind == AddKind::Gain ||
	       kind == AddKind::Compressor || kind == AddKind::ApplicationAudioCapture;
}

const char *proposal_state_name(ProposalState state)
{
	switch (state) {
	case ProposalState::Pending:
		return "pending";
	case ProposalState::Applied:
		return "applied";
	case ProposalState::Rejected:
		return "rejected_by_user";
	case ProposalState::Expired:
		return "expired";
	case ProposalState::Failed:
		return "failed";
	}
	return "unknown";
}

int ProposalBook::add(Proposal proposal)
{
	proposal.id = next_id_++;
	proposal.state = ProposalState::Pending;
	proposals_.push_back(std::move(proposal));
	return proposals_.back().id;
}

const Proposal *ProposalBook::find(int id) const
{
	const auto it =
		std::find_if(proposals_.begin(), proposals_.end(), [&](const Proposal &p) { return p.id == id; });
	return it == proposals_.end() ? nullptr : &*it;
}

Proposal *ProposalBook::find_mutable(int id)
{
	return const_cast<Proposal *>(static_cast<const ProposalBook *>(this)->find(id));
}

bool ProposalBook::mark_applied(int id, const std::vector<bool> &choices, ProfileAudio audio)
{
	Proposal *p = find_mutable(id);
	if (!p || p->state != ProposalState::Pending)
		return false;
	if (!choices.empty()) {
		if (choices.size() != p->items.size())
			return false;
		for (size_t i = 0; i < choices.size(); ++i)
			p->items[i].record["included"] = bool(choices[i]);
	}
	p->state = ProposalState::Applied;
	p->profile_audio = audio;
	return true;
}

void ProposalBook::expire(int id)
{
	auto *p = find_mutable(id);
	if (p && p->state == ProposalState::Pending)
		p->state = ProposalState::Expired;
}

bool ProposalBook::mark_rejected(int id)
{
	Proposal *p = find_mutable(id);
	if (!p || p->state != ProposalState::Pending)
		return false;
	p->state = ProposalState::Rejected;
	return true;
}

bool ProposalBook::mark_failed(int id, const std::string &error)
{
	Proposal *p = find_mutable(id);
	if (!p || p->state != ProposalState::Pending)
		return false;
	p->state = ProposalState::Failed;
	p->error = error;
	return true;
}

std::string ProposalBook::tool_output(int id) const
{
	const Proposal *p = find(id);
	if (!p)
		return R"({"status":"unknown_proposal"})";
	nlohmann::json out = {{"proposal_id", p->id}, {"status", proposal_state_name(p->state)}};
	if (p->tool == kToolAction && p->state == ProposalState::Applied)
		out["status"] = "armed";
	if (p->state == ProposalState::Applied && p->profile_audio != ProfileAudio::NotApplicable) {
		out["status"] = "profile_selected";
		out["audio_settings"] = p->profile_audio == ProfileAudio::Current           ? "current"
					: p->profile_audio == ProfileAudio::RestartRequired ? "restart_required"
											    : "unverified";
	}
	if (!p->error.empty())
		out["error"] = "OBS could not apply this proposal";
	nlohmann::json items = nlohmann::json::array();
	for (const auto &item : p->items) {
		nlohmann::json entry = {{"label", item.label}};
		switch (item.kind) {
		case ProposalItemKind::Change:
			entry["operation"] = "change";
			// ソースやエンコーダーの表示値には任意の文字列や資格情報が含まれる。
			if (const auto target = item.record.value("target", ""); target.rfind("audio_", 0) == 0 ||
										 target == "filter_enabled" ||
										 target == "source_visibility") {
				entry["before"] = item.before;
				entry["after"] = item.after;
			}
			entry["applies"] = apply_timing_name(item.timing);
			break;
		case ProposalItemKind::Add:
			entry["operation"] = "add";
			break;
		case ProposalItemKind::Remove:
			entry["operation"] = "remove";
			break;
		}
		for (const auto *field : {"target", "kind", "scene", "source", "filter", "name"}) {
			if (item.record.contains(field))
				entry[field] = item.record.at(field);
		}
		items.push_back(std::move(entry));
	}
	out["items"] = std::move(items);
	return mask_secrets_in_json(out).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

std::vector<ApplyTiming> notable_timings(const Proposal &proposal)
{
	std::vector<ApplyTiming> timings;
	for (const auto &item : proposal.items) {
		if (item.timing == ApplyTiming::Immediate ||
		    std::find(timings.begin(), timings.end(), item.timing) != timings.end())
			continue;
		timings.push_back(item.timing);
	}
	return timings;
}

} // namespace aia
