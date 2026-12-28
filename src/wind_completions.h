// The solver publishes only the newest immutable field. Its compact
// completion records are independent: two solves may finish before the
// simulation thread next observes the field. Never retain the geometry,
// source array or a superseded grid just for diagnostics.
#pragma once
#include "map_wind.h"
#include <algorithm>
#include <atomic>
#include <memory>
#include <vector>

namespace crew::windflow {
class CompletedSteps {
public:
    struct Record {
        std::uint64_t mission=0,serial=0;
        Area bounds{};
        Diagnostics stats{};
        void Set(const Snapshot& field) noexcept {
            const auto& g=*field.grid;
            bounds={g.minX,g.minZ,g.nx*g.dx,g.nz*g.dz,0,g.nx,g.nz};
            stats=field.stats;
        }
    };
    struct Entry {
        enum class Status { pending,complete,failed };
        std::atomic<Status> status{Status::pending};
        Record record;
        // The worker writes the payload once, after a successful solve
        // and before publishing that field. A retry reuses its entry.
        void Finish(const Snapshot& field) noexcept {
            if(!field.grid || record.mission!=field.mission || record.serial!=field.grid->serial) {
                Failed();return;
            }
            record.Set(field);
            status.store(Status::complete,std::memory_order_release);
        }
        void Failed() noexcept {status.store(Status::failed,std::memory_order_release);}
    };
    using Ticket=std::shared_ptr<Entry>;

    // The vector and all cursors belong exclusively to the simulation
    // thread. Retire failed jobs even if no future grid can be published.
    Ticket Begin(std::uint64_t mission,std::uint64_t serial) noexcept {
        if(mission!=generation) {
            Clear();generation=mission;
        }
        pending.erase(std::remove_if(pending.begin(),pending.end(),[](const Ticket& e) {
            return e->status.load(std::memory_order_acquire)==Entry::Status::failed;
        }),pending.end());
        try {
            auto ticket=std::make_shared<Entry>();
            ticket->record.mission=mission;ticket->record.serial=serial;
            pending.push_back(ticket);return ticket;
        } catch(...) {
            // A failed receipt cannot prevent submission of the real
            // batch. Only a directly observed field can replace it.
            ++allocationFailures;return {};
        }
    }
    template<class Report>
    void Observe(const Snapshot& field,Report report) {
        if(!field.grid || (generation && field.mission!=generation))return;
        generation=field.mission;
        const auto last=field.grid->serial;
        if(last<=consumed)return;
        std::size_t count=0;
        for(const auto& ticket:pending) {
            const auto& r=ticket->record;
            if(r.serial>last)break;
            ++count;
            if(r.mission==generation && r.serial>consumed &&
               ticket->status.load(std::memory_order_acquire)==Entry::Status::complete) {
                report(r);consumed=r.serial;
            }
        }
        pending.erase(pending.begin(),pending.begin()+count);
        if(consumed!=last) {
            // Debug may have just been enabled. Count this visible
            // result, never an assumed number of intervening solves.
            Record value{};value.mission=generation;value.serial=last;value.Set(field);
            report(value);consumed=last;
        }
    }
    void Clear() noexcept {
        pending.clear();generation=consumed=0;allocationFailures=0;
    }
    std::size_t MissingStorage() const noexcept {return allocationFailures;}
private:
    std::vector<Ticket> pending;
    std::uint64_t generation=0,consumed=0;
    std::size_t allocationFailures=0;
};
} // namespace crew::windflow
