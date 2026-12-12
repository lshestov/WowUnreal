#pragma once

#include "IPAddress.h"
#include "SocketSubsystem.h"

namespace WowSocketAddress
{
inline TSharedPtr<FInternetAddr> Resolve(ISocketSubsystem& SocketSubsystem, const FString& Host, int32 Port)
{
    const FAddressInfoResult Info = SocketSubsystem.GetAddressInfo(*Host, nullptr, EAddressInfoFlags::Default, NAME_None);
    if (Info.Results.IsEmpty()) return nullptr;

    // Keep the resolver's first address and the socket subsystem's default address representation.
    const TSharedRef<FInternetAddr> Address = SocketSubsystem.CreateInternetAddr();
    Address->SetRawIp(Info.Results[0].Address->GetRawIp());
    Address->SetPort(Port);
    return Address;
}
}
