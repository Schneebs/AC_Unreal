using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.Linq;
using System.Reflection;
using System.Runtime.CompilerServices;

namespace Decal.Adapter.IDQueue
{
    // Retail schedules callers fairly, rotates their requested objects, and
    // shares attempt/expiry state when several callers request the same ID.
    public abstract class FairRoundRobinScheduleQueue<CALLERTYPE,ACTIONTYPE>
    {
        public class ActionRemovedEventArgs : EventArgs
        {
            public ACTIONTYPE Action {get;}
            internal ActionRemovedEventArgs(ACTIONTYPE action){Action=action;}
        }
        sealed class Pending {internal DateTime Expiry;internal int Attempts;internal readonly List<CALLERTYPE> Owners=new List<CALLERTYPE>();}
        readonly List<CALLERTYPE> callers=new List<CALLERTYPE>();
        readonly Dictionary<CALLERTYPE,List<ACTIONTYPE>> requests=new Dictionary<CALLERTYPE,List<ACTIONTYPE>>();
        readonly Dictionary<ACTIONTYPE,Pending> actions=new Dictionary<ACTIONTYPE,Pending>();
        readonly int maximum;
        readonly ACTIONTYPE absent;
        public int CallerCount=>callers.Count;
        public int ActionCount=>actions.Count;
        public event EventHandler<ActionRemovedEventArgs> OnActionRemoved;
        protected FairRoundRobinScheduleQueue(int maximumTryCount,ACTIONTYPE nullAction){maximum=maximumTryCount;absent=nullAction;}
        protected abstract bool IsActionValidNow(ACTIONTYPE action);
        protected abstract bool IsActionPermanentlyInvalid(ACTIONTYPE action);
        public void ClearAll(){callers.Clear();requests.Clear();actions.Clear();}
        public void DeleteAction(ACTIONTYPE action)
        {
            if(!actions.Remove(action))return;
            foreach(var caller in callers.ToArray())
            {
                requests[caller].Remove(action);
                if(requests[caller].Count==0){requests.Remove(caller);callers.Remove(caller);}
            }
            OnActionRemoved?.Invoke(this,new ActionRemovedEventArgs(action));
        }
        public void DeleteCaller(CALLERTYPE caller)
        {
            if(!requests.TryGetValue(caller,out var owned))return;
            requests.Remove(caller);callers.Remove(caller);
            foreach(var action in owned.ToArray())
            {
                actions[action].Owners.Remove(caller);
                if(actions[action].Owners.Count==0)DeleteAction(action);
            }
        }
        public ReadOnlyCollection<ACTIONTYPE> GetActionsForCaller(CALLERTYPE caller)
        {return (requests.TryGetValue(caller,out var list)?list.ToList():new List<ACTIONTYPE>()).AsReadOnly();}
        public ReadOnlyCollection<CALLERTYPE> GetCallersForAction(ACTIONTYPE action)
        {return (actions.TryGetValue(action,out var state)?state.Owners:new List<CALLERTYPE>()).AsReadOnly();}
        public void Enqueue(CALLERTYPE caller,ACTIONTYPE action,DateTime expiration)
        {
            if(!actions.TryGetValue(action,out var state))actions[action]=state=new Pending {Expiry=expiration};
            if(expiration>state.Expiry)state.Expiry=expiration;
            state.Attempts=0;
            if(!requests.TryGetValue(caller,out var list))
            {requests[caller]=list=new List<ACTIONTYPE>();callers.Insert(0,caller);}
            if(!list.Contains(action)){list.Add(action);state.Owners.Add(caller);}
        }
        static void Rotate<T>(List<T> list){if(list.Count>0){var first=list[0];list.RemoveAt(0);list.Add(first);}}
        public ACTIONTYPE GetNextAction(ref CALLERTYPE requester)
        {
            var remove=new HashSet<ACTIONTYPE>();
            ACTIONTYPE result=absent;
            foreach(var caller in callers.ToArray())
            {
                bool found=false;
                var list=requests[caller];
                foreach(var action in list.ToArray())
                {
                    Rotate(list);
                    if(remove.Contains(action))continue;
                    var state=actions[action];
                    if(state.Expiry<DateTime.Now||IsActionPermanentlyInvalid(action)){remove.Add(action);continue;}
                    if(!IsActionValidNow(action))continue;
                    result=action;requester=caller;found=true;
                    // The SDK returns the last attempt as it removes the entry.
                    if(++state.Attempts>maximum)remove.Add(action);
                    break;
                }
                Rotate(callers);
                if(found)break;
            }
            foreach(var action in remove)DeleteAction(action);
            return result;
        }
    }
    public class UserIDRequestProcessedEventArgs : EventArgs
    {
        public int ObjectId {get;internal set;}
    }
    public class FairIDQueue : FairRoundRobinScheduleQueue<Assembly,int>
    {
        readonly System.Diagnostics.Stopwatch clock=System.Diagnostics.Stopwatch.StartNew();
        long next;
        int priorityId=-1,priorityAttempts;
        public event EventHandler<UserIDRequestProcessedEventArgs> UserIDRequestProcessed;
        public void ShortcircuitID(int lObjectID)
        {
            if(!CoreManager.Current.CharacterFilter.InWorld || lObjectID==-1)return;
            priorityId=lObjectID;
            priorityAttempts=0;
        }
        internal void IdentResponse(int id,bool manual)
        {
            if(id!=priorityId && !manual)return;
            if(id==priorityId)priorityId=-1;
            UserIDRequestProcessed?.Fire(this,new UserIDRequestProcessedEventArgs {ObjectId=id});
        }
        internal void Stop()
        {
            ClearAll();
            priorityId=-1;
            next=0;
        }
        internal FairIDQueue():base(3,-1){}
        [MethodImpl(MethodImplOptions.NoInlining)]
        public void AddToQueue(int id){AddForCaller(id,Assembly.GetCallingAssembly(),DateTime.MaxValue);}
        [MethodImpl(MethodImplOptions.NoInlining)]
        public void AddToQueue(int id,DateTime timeout){AddForCaller(id,Assembly.GetCallingAssembly(),timeout);}
        internal void AddForCaller(int id,Assembly caller,DateTime timeout)
        {
            if(id==-1||!CoreManager.Current.CharacterFilter.InWorld)return;
            Enqueue(caller,id,timeout);Tick();
        }
        internal void Tick()
        {
            if(!CoreManager.Current.CharacterFilter.InWorld||clock.ElapsedMilliseconds<next)return;
            Assembly caller=null;
            int id=priorityId;
            if(id==-1)id=GetNextAction(ref caller);
            else if(++priorityAttempts>3)priorityId=-1;
            if(id==-1)return;
            next=clock.ElapsedMilliseconds+600;
            Companion.Request("ID",id);
        }
        protected override bool IsActionPermanentlyInvalid(int id)=>CoreManager.Current.WorldFilter[id]==null;
        protected override bool IsActionValidNow(int id)
        {
            var world=CoreManager.Current.WorldFilter;
            var item=world[id];var self=world[CoreManager.Current.CharacterFilter.Id];
            return item==null||item.Container!=0||self==null||item.Coordinates().DistanceToCoords(self.Coordinates())<=0.375;
        }
    }
}
namespace Decal.Adapter
{
    public partial class CoreManager
    {
        public IDQueue.FairIDQueue IDQueue {get;}=new IDQueue.FairIDQueue();
    }
}
