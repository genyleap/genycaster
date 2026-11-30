#include "../../ui/app/platform/push/receiver_policy.hpp"

#include <cstdlib>
#include <iostream>

using namespace genycaster::push;
using namespace std::chrono_literals;

namespace {
constexpr auto id = "11111111-2222-4333-8444-555555555555";
constexpr auto other = "22222222-3333-4444-8555-666666666666";
constexpr auto token = "valid-fcm-token:123456789012345";
const std::string secret(43, 'A');
const auto now = ReceiverPolicy::Time{} + 100s;

void require(bool condition, std::string_view message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}
}

int main()
{
    static_assert(subscriptionId(id));
    static_assert(!subscriptionId("11111111-2222-4333-8444-55555555555A"));
    static_assert(!eventId("prove:a"));
    static_assert(!eventId("https://malicious.example/a"));
    static_assert(!endpointToken("abc"));
    static_assert(endpointToken(token));
    static_assert(jsonSafeWnsUri("https://db5.notify.windows.com/?token=example"));
    static_assert(!jsonSafeWnsUri(R"(https://db5.notify.windows.com/?token=bad")"));
    static_assert(activationAllowed(id, "social:123", id));
    static_assert(activationAllowed(id, "", id));
    static_assert(!activationAllowed(id, "prove:secret", id));
    static_assert(!activationAllowed(id, "social:123", other));

    ReceiverPolicy cold;
    require(cold.receive("2","inbox-wake",id,"social:1",id,"",true,now)==Disposition::notify,
        "cold receiver works without a token operation");
    require(cold.receive("2","inbox-wake",id,"social:1",id,"social:1",true,now)==Disposition::ignore,
        "consecutive duplicate is suppressed");
    require(cold.receive("2","inbox-wake",id,"social:1",other,"",true,now)==Disposition::ignore,
        "another subscription is rejected");
    require(cold.receive("2","inbox-wake",id,"social:1",id,"",false,now)==Disposition::ignore,
        "OS permission is mandatory");
    require(cold.receive("1","inbox-wake",id,"",id,"",true,now)==Disposition::notify,
        "version 1 wake remains compatible");
    require(cold.receive("1","inbox-wake",id,"social:1",id,"",true,now)==Disposition::ignore,
        "version 1 cannot smuggle event identifiers");
    require(cold.receive("9","inbox-wake",id,"social:1",id,"",true,now)==Disposition::ignore,
        "unknown versions are rejected");
    require(cold.receive("2","other",id,"social:1",id,"",true,now)==Disposition::ignore,
        "unknown notification kinds are rejected");
    require(cold.receive("2","inbox-wake",id,"prove:"+secret,id,"",true,now)==Disposition::ignore,
        "unsolicited challenge does not surface");

    ReceiverPolicy windows;
    const auto wnsAttempt=windows.begin();
    constexpr auto wns="https://db5.notify.windows.com/?token=example";
    windows.complete(wnsAttempt,TokenStatus::success,wns,0,now,TokenFormat::wnsUri);
    require(windows.takeToken().find(wns)!=std::string::npos,"WNS channel can enter common registration");
    require(windows.receive("2","inbox-wake",other,"prove:"+secret,"","",true,now)==Disposition::proof,
        "WNS uses the same endpoint proof gate");
    windows.cancel();

    ReceiverPolicy state;
    const auto old=state.begin();
    const auto current=state.begin();
    state.complete(old,TokenStatus::success,token,2,now);
    require(state.takeToken().empty(),"stale async completion rejected");
    state.complete(current,TokenStatus::success,token,3,now);
    require(state.takeToken().find(token)!=std::string::npos,"valid token returned once");
    require(state.takeToken().empty(),"token result is consumed");
    require(state.bindingRotation(id,now)==3,"binding uses captured rotation epoch");
    require(state.bindingRotation("invalid",now)==-1,"invalid binding rejected");
    require(state.receive("2","inbox-wake",other,"prove:"+secret,"","",true,now)==Disposition::proof,
        "proof is accepted only inside registration window");
    require(state.receive("2","inbox-wake",other,"prove:"+secret,"","",true,now)==Disposition::ignore,
        "duplicate pending proof ignored");
    require(state.takeProof(id,now).empty(),"wrong challenge identifier rejected");
    require(state.takeProof(other,now)==secret,"correct challenge is consumed");
    require(state.takeProof(other,now).empty(),"challenge cannot be consumed twice");
    require(state.receive("2","inbox-wake",other,"prove:"+secret,"","",true,now+91s)==Disposition::ignore,
        "expired proof rejected");
    require(state.bindingRotation(id,now+91s)==-1,"expired acquisition cannot bind");
    state.cancel();
    state.complete(current,TokenStatus::success,token,3,now);
    require(state.takeToken().empty(),"sign-out invalidates callbacks");
    require(state.bindingRotation(id,now)==-1,"sign-out invalidates local bind");

    const auto denied=state.begin();
    state.complete(denied,TokenStatus::denied,"",0,now);
    require(state.takeToken()==R"({"permission":"denied"})","permission denial is explicit");
    require(state.bindingRotation(id,now)==-1,"denied permission cannot bind");
    state.complete(denied,TokenStatus::success,token,0,now);
    require(state.takeToken().empty(),"a duplicate callback cannot override a completed denial");
    const auto malformed=state.begin();
    state.complete(malformed,TokenStatus::success,"injected\"token",0,now);
    require(state.takeToken()==R"({"error":"registration_failed"})","invalid tokens cannot inject JSON");
    require(state.bindingRotation(id,now)==-1,"malformed token cannot bind");

    const auto bounded=state.begin();
    state.complete(bounded,TokenStatus::success,token,4,now);
    for (int i=0;i<9;++i) {
        auto challenge=std::string(id);
        challenge.back()=static_cast<char>('0'+i);
        require(state.receive("2","inbox-wake",challenge,"prove:"+secret,"","",true,now)==Disposition::proof,
            "bounded challenge insertion");
    }
    auto first=std::string(id);first.back()='0';
    require(state.takeProof(first,now).empty(),"oldest pending challenge evicted");
    auto last=std::string(id);last.back()='8';
    require(state.takeProof(last,now)==secret,"newest challenge retained");
    std::cout << "Android headless C++ push policy passed\n";
}
