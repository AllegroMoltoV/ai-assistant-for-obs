#pragma once

// QCef panel ABI v3, obsproject/obs-browser (GPL), OBS Studio 33.0.3.
// https://github.com/obsproject/obs-browser/blob/08a0ada1d77b7003735823ff07cf1be1fb427ac1/panel/browser-panel.hpp
// OBS SDKに同梱されないため、インターフェースの宣言と取得処理だけを使用する。
#include <obs-module.h>
#include <util/platform.h>
#include <util/util.hpp>
#include <QWidget>
#include <string>

class QCefWidget;
struct QCefCookieManager;

struct QCef {
	virtual ~QCef() {}

	virtual bool init_browser(void) = 0;
	virtual bool initialized(void) = 0;
	virtual bool wait_for_browser_init(void) = 0;

	virtual QCefWidget *create_widget(QWidget *parent, const std::string &url,
					  QCefCookieManager *cookie_manager = nullptr) = 0;

	virtual QCefCookieManager *create_cookie_manager(const std::string &storage_path,
							 bool persist_session_cookies = false) = 0;

	virtual BPtr<char> get_cookie_path(const std::string &storage_path) = 0;

	virtual void add_popup_whitelist_url(const std::string &url, QObject *obj) = 0;
	virtual void add_force_popup_url(const std::string &url, QObject *obj) = 0;
};

static inline void *get_browser_lib()
{
	obs_module_t *browserModule = obs_get_module("obs-browser");

	if (!browserModule) {
		return nullptr;
	}

	return obs_get_module_lib(browserModule);
}

static inline QCef *obs_browser_init_panel(void)
{
	void *lib = get_browser_lib();
	QCef *(*create_qcef)(void) = nullptr;

	if (!lib) {
		return nullptr;
	}

	create_qcef = (decltype(create_qcef))os_dlsym(lib, "obs_browser_create_qcef");

	if (!create_qcef) {
		return nullptr;
	}

	return create_qcef();
}

static inline int obs_browser_qcef_version(void)
{
	void *lib = get_browser_lib();
	int (*qcef_version)(void) = nullptr;

	if (!lib) {
		return 0;
	}

	qcef_version = (decltype(qcef_version))os_dlsym(lib, "obs_browser_qcef_version_export");

	if (!qcef_version) {
		return 0;
	}

	return qcef_version();
}
