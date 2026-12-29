// BananaTube Phase 6+ - opt-in Google account sign-in via OAuth 2.0 TV/limited-input device flow.
// No password is ever handled by BananaTube; the user approves a one-time code on Google's own page.
// Refresh token is stored locally in account.conf (chmod 0600 where the filesystem honours modes; BananaOS /data
// is exFAT fmask/dmask=0000 so the mode is advisory there) and used only for TVHTML5 personalised feeds.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

class GoogleAuthService
{
public:
	enum Status { SignedOut = 0, RequestingCode = 1, WaitingForUser = 2, Exchanging = 3, SignedIn = 4, Failed = 5 };

	GoogleAuthService();
	~GoogleAuthService();

	void init(const std::string& stateDir);
	void shutdown();

	// Starts a new one-time-code sign-in in the background (cancels any previous pending flow).
	void startSignIn();
	void cancelSignIn();
	void signOut();

	bool signedIn() const { return signedIn_.load(); }
	Status status() const { return (Status)status_.load(); }
	std::string userCode() const;
	std::string verificationUrl() const;
	std::string accountName() const;
	std::string accountAvatarUrl() const;
	std::string error() const;
	uint64_t version() const { return version_.load(); }
	bool networkTrouble() const { return networkTrouble_.load(); }

	// Returns a valid Bearer access token, refreshing it synchronously if needed ("" if signed out/unavailable).
	std::string accessToken();
	static std::string accountFilePath(const std::string& stateDir);

private:
	struct Job
	{
		uint64_t gen = 0;
		std::string deviceCode, userCode, verificationUrl;
		int interval = 5;
		int expiresIn = 1800;
	};

	void workerLoop();
	void doSignIn(Job job);
	bool startDeviceCode(Job& job, uint64_t gen, std::string& err);
	bool pollForToken(Job& job, std::string& access, std::string& refresh, long long& expiresIn, std::string& err, bool& pending, bool& slowDown);
	bool refreshAccessLocked(std::string& err);
	void fetchAccountName(const std::string& access, uint64_t gen);
	void revokeToken(const std::string& refresh);
	bool httpPost(const std::string& url, const std::string& body, const std::string& contentType, const std::string& bearer,
	              const std::string& ua, std::string& response, long& code, bool cancellable, uint64_t gen, std::string& err);
	void sleepInterruptible(int ms, uint64_t gen);
	bool isCancelled(uint64_t gen) const { return cancelGen_.load() != gen; }
	void setTrouble(Status st, const std::string& err);
	void clearAccountFile();
	void loadAccountFile();
	void saveAccountFile(const std::string& refresh, const std::string& name);

	std::thread worker_;
	std::condition_variable cv_;
	bool stop_ = false, hasSignIn_ = false, hasRevoke_ = false;
	Job job_;
	std::string revokeToken_;
	uint64_t nextGen_ = 0;
	std::atomic<uint64_t> cancelGen_{0};

	mutable std::mutex m_; // UI-visible state
	std::string stateDir_;
	std::string userCode_, verificationUrl_, error_, accountName_, accountAvatarUrl_;
	bool hasProfileRefresh_ = false;
	std::atomic<bool> signedIn_{false};
	std::atomic<int> status_{SignedOut};
	std::atomic<bool> networkTrouble_{false};
	std::atomic<uint64_t> version_{0};

	mutable std::mutex tokenM_; // token material; never logged
	std::string refreshToken_, accessToken_;
	long long accessExpiryMs_ = 0;
	long long lastRefreshFailLog_ = 0;
};
