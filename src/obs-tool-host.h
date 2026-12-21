#pragma once

#include "core/session.h"
#include "obs-selection.h"
#include <map>
#include <obs-frontend-api.h>

namespace aia {

// Session の道具の実行先。obs-tools の関数をメインスレッドで呼ぶ
class ObsToolHost : public ToolHost {
	unsigned long long next_selection_ = 1;
	std::map<std::string, Selection> selections_;
	const Selection *selection(const std::string &ref) const;

	std::map<std::string, std::string> grants_;
	bool permitted(const std::string &source, const std::string &filter) const;
	bool apply_batch(const Proposal &proposal, std::string &error);

	unsigned long long setup_revision_ = 0, profile_changes_ = 0, collection_changes_ = 0;
	bool apply_setup(const Proposal &, std::string &);
	struct RunningAction {
		Action spec;
		ActionRow row;
		nlohmann::json binding;
		SceneTrigger trigger;

		bool switching = false;
		bool pending = false;
		bool retry_disable = false;
		std::string file, cipher;
		nlohmann::json args;
	};
	std::vector<RunningAction> actions_;
	enum class Stream { Offline, Starting, Started, Live, Stopping, Stopped };
	Stream stream_ = Stream::Offline;
	unsigned long long stream_epoch_ = 0, action_revision_ = 0, next_action_ = 1;
	bool ticking_ = false;
	bool save_action(RunningAction &);
	void restore_actions();
	void next_stream();
	void suspend(RunningAction &, const std::string &);
	bool matches(const RunningAction &) const;
	bool loaded_ = false;
	void retire(RunningAction &, const std::string &);
	void stop_actions(const char *reason);

	std::string created_scene_id_;
	bool apply_scene(const Proposal &, std::string &);

public:
	bool setup_event(obs_frontend_event event);
	void action_event(obs_frontend_event event);
	void tick_actions();
	bool arm_action(const Proposal &, Approval, std::string &) override;
	void edit_action(unsigned long long, ActionEdit) override;
	Parsed<Proposal> prepare_action(const Action &) override;
	unsigned long long action_revision() const override { return action_revision_; }
	std::vector<ActionRow> action_rows() const override;
	void stop_action(unsigned long long) override;
	std::string setup_identity() const override;
	ProfileAudio profile_audio() const override;
	Parsed<Proposal> prepare_setup(const std::string &action, const std::string &name,
				       const std::string &reason) override;
	Parsed<Proposal> prepare_scene(const SceneRequest &) override;
	bool scene_finished(const Proposal &, std::string &) override;
	Parsed<Proposal> prepare_batch(const BatchRequest &request) override;
	Parsed<Proposal> prepare_inspection(const nlohmann::json &) override;
	bool inspect(const Proposal &, const std::vector<bool> &, nlohmann::json &) override;
	std::vector<std::pair<std::string, std::string>> selectable_types() override;
	std::string select_local(const std::string &type, const std::string &file) override;
	void clear_selections() override
	{
		selections_.clear();
		grants_.clear();
	}
	std::string run_read_tool(const std::string &name, const std::string &arguments) override;
	Parsed<Proposal> prepare_change(const ChangeRequest &request) override;
	Parsed<Proposal> prepare_add(const AddRequest &request) override;
	Parsed<Proposal> prepare_remove(const RemoveRequest &request) override;
	bool awaiting_initialization(const Proposal &proposal) override;
	bool apply(const Proposal &proposal, std::string &error) override;
};

} // namespace aia
