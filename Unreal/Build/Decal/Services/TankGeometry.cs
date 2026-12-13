using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Threading;
using Decal.Adapter;

namespace Legacy
{
    // vTank caches its synchronous answer when ranking a monster. Complete the
    // query on the pipe reader so a pending reply is never cached as a wall.
    public static class TankGeometry
    {
        sealed class Probe
        {
            public int Serial;
            public double Answered;
            public bool Clear;
        }
        static readonly Stopwatch Clock=Stopwatch.StartNew();
        static readonly Dictionary<string,Probe> Probes=new Dictionary<string,Probe>();
        static int serial;
        static readonly object Gate=new object();
        internal static void Reset(){lock(Gate){Probes.Clear();Monitor.PulseAll(Gate);}}
        public static bool Pet(){return Query(0,0,0,0,0);}
        public static bool Projectile(int kind,int target,int height,double radius,double step)
        {
            return Query(kind,target,height,radius,step);
        }
        static bool Query(int kind,int target,int height,double radius,double step)
        {
            var core=CoreManager.Current;
            if(!core.CharacterFilter.InWorld)return false;
            string key=String.Format(CultureInfo.InvariantCulture,"{0}\t{1}\t{2}\t{3:R}\t{4:R}",
                kind,target,height,radius,step);
            lock(Gate)
            {
                double now=Clock.Elapsed.TotalSeconds;
                Probe probe;
                if(Probes.TryGetValue(key,out probe)&&now-probe.Answered<0.35)return probe.Clear;
                if(Probes.Count>=128)Probes.Clear();
                probe=new Probe{Serial=unchecked(++serial),Answered=-1};
                Probes[key]=probe;
                DecalHost.Output.WriteLine("GEOMETRY\t"+core.CharacterFilter.Id+"\t"+probe.Serial+"\t"+key);
                // Only the separate DLL host waits. A stopped or overloaded
                // game cannot leave its plugin thread waiting indefinitely.
                while(probe.Answered<0)
                {
                    double remaining=0.5-(Clock.Elapsed.TotalSeconds-now);
                    if(remaining<=0)break;
                    Monitor.Wait(Gate,TimeSpan.FromSeconds(remaining));
                }
                return probe.Answered>=0&&probe.Clear;
            }
        }
        internal static bool TryReceive(string line)
        {
            if(!line.StartsWith("GEOMETRY\t",StringComparison.Ordinal))return false;
            string[] fields=line.Split('\t');
            int id;
            if(fields.Length!=3||!int.TryParse(fields[1],out id)||(fields[2]!="1"&&fields[2]!="0"))return true;
            lock(Gate)
            {
                foreach(var probe in Probes.Values)
                {
                    if(probe.Serial!=id)continue;
                    probe.Clear=fields[2]=="1";
                    probe.Answered=Clock.Elapsed.TotalSeconds;
                    Monitor.PulseAll(Gate);
                    break;
                }
            }
            return true;
        }
    }
}
