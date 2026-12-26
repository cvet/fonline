namespace FOnline;

using System.Collections.Generic;
using System.Threading.Tasks;

public static class ResourceDeliveryExtensions
{
#if SERVER

    // The engine sends the client of the player what it lacks for the owners. The task ends exactly once, also when
    // the player leaves, so entities the caller covers before the wait have to be covered anew after it
    public static Task<ResourceWaitResult> RequireResourcesAsync([RequiresCover] this Player player, string ownerType, List<string> ownerIds)
    {
        ScriptSynchronizationContext.VerifyCanYield();
        var completion = new TaskCompletionSource<ResourceWaitResult>();
        player.RequireResources(ownerType, ownerIds, result => completion.TrySetResult(result));
        return completion.Task;
    }

#endif
}
