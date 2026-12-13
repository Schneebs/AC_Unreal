using System;
using System.Drawing;

// Translate SkunkVision's public settings into the client's terrain overlay.
namespace RenderHookLib
{
    public interface ISVRenderHook
    {
        void Init(object service);
#pragma warning disable 0465 // Exact legacy interface member, implemented explicitly below.
        void Finalize();
#pragma warning restore 0465
        bool fEnabled {set;}
        bool fLight {set;}
        bool fSlope {set;}
        bool fWater {set;}
        int colorLight {set;}
        int colorSlope {set;}
        int colorWater {set;}
    }
    public interface SVRenderHook : ISVRenderHook {}
    public sealed class SVRenderHookClass : SVRenderHook
    {
        bool initialized,enabled,light,slope,water;
        int lightColor=Color.White.ToArgb(),slopeColor=Color.Red.ToArgb(),waterColor=Color.Red.ToArgb();
        string last;
        public void Init(object service)
        {
            if(!(service is Decal.Adapter.Wrappers.DecalWrapper))throw new NotSupportedException("The terrain overlay requires the Decal host.");
            initialized=true;
            Update();
        }
        void ISVRenderHook.Finalize(){enabled=false;Update();initialized=false;}
        public bool fEnabled {set{enabled=value;Update();}}
        public bool fLight {set{light=value;Update();}}
        public bool fSlope {set{slope=value;Update();}}
        public bool fWater {set{water=value;Update();}}
        public int colorLight {set{lightColor=value;Update();}}
        public int colorSlope {set{slopeColor=value;Update();}}
        public int colorWater {set{waterColor=value;Update();}}
        void Update()
        {
            int flags=enabled?((light?1:0)|(slope?2:0)|(water?4:0)):0;
            string line="TERRAIN\t"+flags+"\t"+lightColor+"\t"+slopeColor+"\t"+waterColor;
            if(!initialized || last==line)return;
            DecalHost.Output.WriteLine(line);
            last=line;
        }
    }
}
