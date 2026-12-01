#pragma once

#include "Translation.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>
#include <roapi.h>
#include <winrt/base.h>

namespace chat {
struct Job {
    uint64_t id;
    Provider provider;
    size_t language;
    std::string source;
    bool automatic;
    std::chrono::steady_clock::time_point queuedAt = std::chrono::steady_clock::now();
    ScreenshotInput screenshot{};
    bool resolveLinks = false;
    std::string guildId;
    bool chineseLinks = false;
};

struct Completed {
    uint64_t id;
    size_t language;
    Translation translation;
};

class Worker {
public:
    explicit Worker(std::shared_future<std::wstring> glossary = {}, std::optional<std::promise<std::wstring>> refresh = {},
        std::filesystem::path dataDirectory = {})
        : thread_([this, glossary = std::move(glossary), refresh = std::move(refresh),
            dataDirectory = std::move(dataDirectory)](std::stop_token stop) mutable {
            Run(stop, std::move(glossary), std::move(refresh), std::move(dataDirectory));
        }) {}

    void RequestStop() { thread_.request_stop(); wake_.notify_all(); }

    bool Enqueue(Job job)
    {
        std::lock_guard lock(mutex_);
        if (jobs_.size() >= 24) {
            const auto queuedAuto = std::ranges::find(jobs_, true, &Job::automatic);
            if (queuedAuto == jobs_.end()) return false;
            Finish(*queuedAuto, {{}, Failure::Cancelled});
            jobs_.erase(queuedAuto);
        }
        const auto position = job.automatic ? jobs_.end() : std::ranges::find(jobs_, true, &Job::automatic);
        jobs_.insert(position, std::move(job));
        wake_.notify_one();
        return true;
    }

    void CancelQueued(bool onlyAutomatic)
    {
        std::lock_guard lock(mutex_);
        std::erase_if(jobs_, [&](const Job& job) {
            if (onlyAutomatic && !job.automatic) return false;
            Finish(job, {{}, Failure::Cancelled});
            return true;
        });
    }

    std::deque<Completed> TakeResults()
    {
        std::lock_guard lock(mutex_);
        return std::exchange(results_, {});
    }

private:
    void Finish(const Job& job, Translation translation)
    {
        if (results_.size() == 192) results_.pop_front();
        results_.push_back({job.id, job.language, std::move(translation)});
    }

    void Run(std::stop_token stop, std::shared_future<std::wstring> glossary, std::optional<std::promise<std::wstring>> refresh,
        std::filesystem::path dataDirectory)
    {
        const auto apartment = RoInitialize(RO_INIT_MULTITHREADED);
        if (SUCCEEDED(apartment)) {
            const std::lock_guard lock(apartmentMutex_);
            ++apartmentUsers_;
        }
        Translator translator(std::move(glossary), std::move(dataDirectory));
        if (refresh) {
            std::wstring prompt;
            if (SUCCEEDED(apartment) && !stop.stop_requested()) {
                try { prompt = translator.LoadGlossary(stop); }
                catch (const std::exception&) { /* Translation can continue without optional glossary context. */ }
            }
            refresh->set_value(std::move(prompt));
        }
        while (!stop.stop_requested()) {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, stop, [&] { return !jobs_.empty(); });
            if (stop.stop_requested()) break;
            if (jobs_.front().automatic)
                wake_.wait_until(lock, stop, std::chrono::steady_clock::now() + std::chrono::milliseconds(200),
                    [&] { return jobs_.empty() || !jobs_.front().automatic || jobs_.size() >= 8; });
            if (stop.stop_requested()) break;
            if (jobs_.empty()) continue;
            auto job = std::move(jobs_.front());
            jobs_.pop_front();
            if (job.automatic && std::chrono::steady_clock::now() - job.queuedAt >= std::chrono::seconds(20)) {
                Finish(job, {{}, Failure::Cancelled});
                continue;
            }
            std::vector<Job> batch;
            batch.push_back(std::move(job));
            size_t bytes = batch.front().source.size();
            const auto compatible = [&](const Job& next) {
                const auto& first = batch.front();
                return first.automatic && next.automatic && !first.screenshot.pixels && !next.screenshot.pixels
                    && first.language == next.language && first.provider.endpoint == next.provider.endpoint
                    && first.provider.model == next.provider.model && first.provider.apiKey == next.provider.apiKey
                    && first.provider.format == next.provider.format && first.provider.claudeBearer == next.provider.claudeBearer
                    && bytes + next.source.size() <= 16000;
            };
            while (batch.size() < 8 && !jobs_.empty() && compatible(jobs_.front())) {
                if (std::chrono::steady_clock::now() - jobs_.front().queuedAt < std::chrono::seconds(20)) {
                    bytes += jobs_.front().source.size();
                    batch.push_back(std::move(jobs_.front()));
                } else Finish(jobs_.front(), {{}, Failure::Cancelled});
                jobs_.pop_front();
            }
            lock.unlock();
            std::vector<Translation> results(batch.size(), Translation{{}, Failure::Cancelled});
            try {
                if (SUCCEEDED(apartment)) {
                    if (batch.size() == 1) results[0] = TranslateJob(translator, batch.front(), stop);
                    else {
                        std::vector<std::string> sources;
                        for (const auto& entry : batch) sources.push_back(entry.source);
                        results = translator.TranslateBatch(batch.front().provider, batch.front().language, sources, stop);
                    }
                } else for (auto& result : results) result.failure = Failure::Network;
            } catch (const std::exception&) {
                for (auto& result : results) result = {{}, Failure::Response};
            }
            lock.lock();
            for (size_t i = 0; i < batch.size(); ++i) Finish(batch[i], std::move(results[i]));
        }
        if (SUCCEEDED(apartment)) {
            const std::lock_guard lock(apartmentMutex_);
            // Cached WinRT factories cannot outlive the last translation apartment.
            if (--apartmentUsers_ == 0) winrt::clear_factory_cache();
            RoUninitialize();
        }
    }

    static Translation TranslateJob(Translator& translator, const Job& job, std::stop_token stop)
    {
        if (job.resolveLinks) return translator.ResolveLinks(job.source, stop, job.guildId, job.chineseLinks);
        if (job.screenshot.pixels) return translator.TranslateScreenshot(job.provider, job.language, job.screenshot, stop);
        return translator.Translate(job.provider, job.language, job.source, job.automatic, stop);
    }

    std::mutex mutex_;
    inline static std::mutex apartmentMutex_;
    inline static size_t apartmentUsers_ = 0;
    std::condition_variable_any wake_;
    std::deque<Job> jobs_;
    std::deque<Completed> results_;
    // Destroy and join the thread before its queues and synchronization objects.
    std::jthread thread_;
};
}
