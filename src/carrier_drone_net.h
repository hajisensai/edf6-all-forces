#pragma once
#include <cstddef>
#include <cstdint>

namespace crew {
struct CommandNetworkContext;
namespace carrier_drone_net {
constexpr std::uint32_t kMagic=0x51444641u; // AFDQ
constexpr std::uint8_t kVersion=1;
constexpr std::size_t kWireBytes=80;
constexpr unsigned kMaxPeers=1024,kMaxSpawnKind=2,kRecall=3,kMaxKind=kRecall,kMaxSlot=5;
constexpr float kMaxAnchor=1.0e6f;
static_assert(kWireBytes<1024,"one authenticated support-extension payload");
// Only a request (spawn kinds 0..2; recall kind kRecall with slot/anchor zero).
// The host resolves this registered parent, authenticates the
// real seated driver and derives the creation matrix / team / owner itself.
struct Request {
    std::uint64_t epoch=0,nonce=0;
    unsigned char parentId[32]{};
    std::uint8_t kind=0,slot=0;
    float anchor[3]{};
};
bool ValidId(const unsigned char*) noexcept;
bool ValidRequest(const Request&) noexcept;
bool Owned(const void*,std::size_t) noexcept;
std::uint32_t Checksum(const unsigned char*,std::size_t) noexcept;
bool Encode(const Request&,void*,std::size_t) noexcept;
bool Decode(const void*,std::size_t,Request&) noexcept;
struct Hooks {
    void* user=nullptr;
    bool (*handle)(void*,std::uint32_t peer,const char* authenticatedPuid,
        const unsigned char* parentId,unsigned kind,unsigned slot,const float* anchor) noexcept=nullptr;
};
// The support poll is the only consumer, on the game thread. Successful sends
// use its reliable ordered channel. This protocol never creates objects and
// never adds a second spawn/ACK/activate transaction beside support Session.
// The room's epoch (the support session's) scopes every nonce: another epoch forgets them all (Reset); another room
// under the same epoch, or an epoch once forgotten, is refused until the next one (a replay of a forgotten nonce). A
// context not ready a while with the same epoch after (a link down and back, EDF6Coop ABI 3) is a pause: the nonces
// kept on both sides, so a request is never run twice.
// A guest's request whose link to the host ended before it was known to arrive (Joined: the host's session anew) is
// sent again once, with its own nonce, while younger than kRetryMs: the host runs a nonce at most once (Receive), so a
// copy that did arrive before is dropped there. Until 2026-12-15 a request lost with its generation was never sent
// again: the player's press did nothing. kRetryMs covers EDF6Coop's longest link end, its TIMEOUT (20 s without a packet,
// edf-coop-stable edf-coop-stable:docs/extension-abi-v3.md), and the new generation's handshake after it.
constexpr std::uint64_t kRetryMs=30000;
class Protocol {
public:
    explicit Protocol(Hooks hooks={}) noexcept:hooks_(hooks) {}
    void Reset() noexcept;
    void Update(const CommandNetworkContext&,std::uint64_t now) noexcept;
    // A guest's request: true once queued, sent now or, its host's link down (the send refused), held and sent when the
    // host's session is back within kRetryMs (Joined). False: not a request this context can make (not ready, the host,
    // bad arguments): nothing spent.
    bool Submit(const unsigned char parentId[32],unsigned kind,unsigned slot,const float anchor[3]) noexcept;
    // The channel's joined: `peer`'s session anew. A guest resends its last request to its host (see above).
    void Joined(std::uint32_t peer) noexcept;
    // The room's origin moved: the request kept for a resend asks for the same place (its channel tags the origin at the send).
    void MoveOrigin(const float* off) noexcept;
    // true means a valid, fresh request was consumed, even if authorization or
    // the support transaction rejected it. Such a nonce must never run again.
    bool Receive(std::uint32_t peer,const char* authenticatedPuid,const void*,std::size_t) noexcept;
    bool Ready() const noexcept {return ready_;}
    std::uint64_t Epoch() const noexcept {return epoch_;}
private:
    struct Peer {std::uint64_t nonce=0;char puid[65]{};};
    Hooks hooks_{};
    bool ready_=false,host_=false;
    std::uint64_t epoch_=0,retiredEpoch_=0,nextNonce_=0,now_=0;
    // A guest's last request: its bytes, when it was made; kept for a resend (Joined) until kRetryMs.
    unsigned char last_[kWireBytes]{};
    std::uint64_t lastAt_=0;
    bool lastHeld_=false;
    std::uint32_t hostPeer_=0,peerCount_=0;
    char localPuid_[65]{};
    bool (*send_)(std::uint32_t,const void*,std::size_t) noexcept=nullptr;
    Peer peers_[kMaxPeers+1]{};
};
} // namespace carrier_drone_net

// The dispatcher owns all native permission checks and calls the existing
// support Session's prepared-plan transaction. false has no local fallback.
bool HandleCarrierDroneNetworkRequest(std::uint32_t peer,const char* authenticatedPuid,
    const unsigned char parentId[32],unsigned kind,unsigned slot,const float anchor[3]) noexcept;
void UpdateCarrierDroneNetwork(const CommandNetworkContext&,std::uint64_t now) noexcept;
void CarrierDroneNetworkJoined(std::uint32_t peer) noexcept;
bool ReceiveCarrierDroneNetwork(std::uint32_t peer,const char* authenticatedPuid,
    const void*,std::size_t,std::uint64_t now) noexcept;
void ResetCarrierDroneNetwork() noexcept;
// true only means the request is queued: sent, or held while the host's link is down and sent once its session is back
// (Protocol::Joined, within kRetryMs); the caller shows it queued (kCarrierDroneRequestQueued), never failed then made.
// The existing support transaction owns creation, registration, owner binding, ACKs and activation. A rejected or failed
// one is made again only by a real next input, using a new nonce.
bool SubmitCarrierDroneNetworkRequest(const unsigned char parentId[32],unsigned kind,
    unsigned slot,const float anchor[3]) noexcept;
} // namespace crew
