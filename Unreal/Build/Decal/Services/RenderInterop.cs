using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;
using Decal.Adapter.Wrappers;
using Decal.Interop.Core;

namespace Decal.Interop.Render
{
    public delegate void IRenderServiceEvents_DeviceLostEventHandler();
    public interface IRenderServiceEvents_Event { event IRenderServiceEvents_DeviceLostEventHandler DeviceLost; }
    public interface IRenderTarget { void DrawImage(int buffer,int size,ref tagRECT destination,int colorKey); }
    public interface IHUDView
    {
        bool Enabled {set;}
        void BeginRender(bool clear);
        void EndRender();
        void Fill(ref tagRECT area,int color);
        void TilePortalImage(int id,ref tagRECT area);
        void BeginText(string face,int size,int weight,bool italic);
        void WriteText(ref tagRECT area,int color,int flags,string text);
        void EndText();
    }
    public interface IRenderService
    {
        HUDView CreateHUD(ref tagRECT region);
        void RemoveHUD(HUDView view);
    }
    public class RenderService : IRenderService,IRenderServiceEvents_Event
    {
        internal static readonly RenderService Instance=new RenderService();
        readonly HashSet<int> pendingTiles=new HashSet<int>();
        public event IRenderServiceEvents_DeviceLostEventHandler DeviceLost;
        internal void Reset(){DeviceLost?.Invoke();}
        internal void AwaitTile(int id)
        {
            if(DeviceLost!=null && pendingTiles.Count<512)pendingTiles.Add(id);
        }
        internal void TileReady(int id)
        {
            if(pendingTiles.Remove(id))Reset();
        }
        public HUDView CreateHUD(ref tagRECT region){return new HUDView(region);}
        public void RemoveHUD(HUDView view){view?.Dispose();}
    }
    public class HUDView : IHUDView,IRenderTarget,IDisposable
    {
        readonly Hud hud;
        static Rectangle Bounds(tagRECT r){return Rectangle.FromLTRB(r.left,r.top,r.right,r.bottom);}
        internal HUDView(tagRECT region){hud=new Hud {Region=Bounds(region)};}
        public bool Enabled {set{hud.Enabled=value;}}
        public void BeginRender(bool clear){hud.BeginRender();if(clear)hud.Clear();}
        public void EndRender(){hud.EndRender();}
        public void Fill(ref tagRECT area,int color){hud.Fill(Bounds(area),Color.FromArgb(color));}
        public void TilePortalImage(int id,ref tagRECT area)
        {
            var image=HudRenderTarget.PortalBitmap(id);
            if(image==null)
            {
                RenderService.Instance.AwaitTile(id>0 && id<=65535?id|0x06000000:id);
                return;
            }
            var region=Bounds(area);
            using(var g=Graphics.FromImage(hud.Surface))
            using(var brush=new TextureBrush(image))
            {brush.TranslateTransform(region.X,region.Y);g.FillRectangle(brush,region);}
        }
        public void BeginText(string face,int size,int weight,bool italic){hud.BeginText(face,size,(FontWeight)weight,italic);}
        public void WriteText(ref tagRECT area,int color,int flags,string text)
        {hud.WriteText(text,Color.FromArgb(color),(WriteTextFormats)flags,Bounds(area));}
        public void EndText(){hud.EndText();}
        public void DrawImage(int buffer,int size,ref tagRECT destination,int colorKey)
        {
            if(buffer==0 || size<=0 || size>16*1024*1024)throw new ArgumentOutOfRangeException(nameof(size));
            var bytes=new byte[size];
            Marshal.Copy(new IntPtr(buffer),bytes,0,size);
            using(var stream=new MemoryStream(bytes,false))
            using(var image=new Bitmap(stream))
            using(var attributes=new ImageAttributes())
            using(var graphics=Graphics.FromImage(hud.Surface))
            {
                var key=Color.FromArgb(colorKey);
                attributes.SetColorKey(key,key);
                graphics.DrawImage(image,Bounds(destination),0,0,image.Width,image.Height,GraphicsUnit.Pixel,attributes);
            }
        }
        public void Dispose(){hud.Dispose();}
    }
}
