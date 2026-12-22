using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Windows.Forms;
using VirindiViewService;

namespace Decal.Adapter.Wrappers
{
    public enum FontWeight {DoNotCare=0,Thin=100,ExtraLight=200,UltraLight=200,Light=300,Regular=400,Normal=400,Medium=500,SemiBold=600,DemiBold=600,Bold=700,ExtraBold=800,UltraBold=800,Black=900,Heavy=900}
    [Flags]
    public enum WriteTextFormats {None=0,Center=1,Right=2,VerticalCenter=4,Bottom=8,WordBreak=16,SingleLine=32,ExpandTabs=64,NoClip=256,RightToLeftReading=131072}
    public class RenderServiceWrapper
    {
        public Hud CreateHud(Rectangle rect){return new Hud {Region=rect};}
        public void RemoveHud(Hud hud){hud?.Dispose();}
    }
    public class HudRenderTarget : IDisposable
    {
        internal Bitmap Surface;
        internal bool Dirty=true;
        private Graphics graphics;
        private Font font;
        private Rectangle region;
        public bool Lost {get;private set;}
        public Rectangle Constraint=>new Rectangle(Point.Empty,Region.Size);
        public Rectangle Region
        {
            get{return region;}
            set
            {
                if(value.Width>4096||value.Height>4096)throw new ArgumentOutOfRangeException("Region");
                if(Surface==null||region.Size!=value.Size)
                {
                    graphics?.Dispose();Surface?.Dispose();
                    Surface=new Bitmap(Math.Max(1,value.Width),Math.Max(1,value.Height));
                    graphics=Graphics.FromImage(Surface);
                }
                region=value;
                Dirty=true;
            }
        }
        public void BeginRender(){BeginRender(false);}
        public void BeginRender(bool enableTextureFilter)
        {
            if(Surface==null)Region=region;
            graphics.PixelOffsetMode=PixelOffsetMode.Half;
            graphics.InterpolationMode=enableTextureFilter?InterpolationMode.Bilinear:InterpolationMode.NearestNeighbor;
        }
        internal static int PaintCount;
        public void EndRender(){++PaintCount;Dirty=true;}
        public void Clear(){graphics.Clear(Color.Transparent);}
        public void Clear(Rectangle rect)
        {
            var old=graphics.CompositingMode;graphics.CompositingMode=System.Drawing.Drawing2D.CompositingMode.SourceCopy;
            graphics.FillRectangle(Brushes.Transparent,rect);graphics.CompositingMode=old;
        }
        public void Fill(Color color){graphics.Clear(color);}
        public void Fill(Rectangle rect,int color){Fill(rect,Color.FromArgb(color));}
        public void Fill(Rectangle rect,Color color){using(var brush=new SolidBrush(color))graphics.FillRectangle(brush,rect);}
        public void BeginText(string face,int size){BeginText(face,size,FontWeight.Regular,false);}
        public void BeginText(string face,int size,FontWeight weight,bool italic)
        {
            EndText();
            font=new Font(face,Math.Max(1,Math.Min(96,size)),((int)weight>=700?FontStyle.Bold:0)|(italic?FontStyle.Italic:0),GraphicsUnit.Pixel);
        }
        public void EndText(){font?.Dispose();font=null;}
        public void WriteText(string text){WriteText(text,Color.Black);}
        public void WriteText(string text,Color color){WriteText(text,color,WriteTextFormats.None,Constraint);}
        public void WriteText(string text,int color,WriteTextFormats flags,Rectangle rect){WriteText(text,Color.FromArgb(color),flags,rect);}
        public void WriteText(string text,Color color,WriteTextFormats flags,Rectangle rect)
        {
            using(var brush=new SolidBrush(color))
            using(var style=new StringFormat())
            {
                if((flags&WriteTextFormats.Center)!=0)style.Alignment=StringAlignment.Center;
                if((flags&WriteTextFormats.Right)!=0)style.Alignment=StringAlignment.Far;
                if((flags&WriteTextFormats.VerticalCenter)!=0)style.LineAlignment=StringAlignment.Center;
                if((flags&WriteTextFormats.Bottom)!=0)style.LineAlignment=StringAlignment.Far;
                if((flags&WriteTextFormats.WordBreak)==0||(flags&WriteTextFormats.SingleLine)!=0)style.FormatFlags|=StringFormatFlags.NoWrap;
                if((flags&WriteTextFormats.RightToLeftReading)!=0)style.FormatFlags|=StringFormatFlags.DirectionRightToLeft;
                if((flags&WriteTextFormats.NoClip)!=0)style.FormatFlags|=StringFormatFlags.NoClip;
                graphics.DrawString(text,font??SystemFonts.DefaultFont,brush,rect,style);
            }
        }
        public void DrawImage(Image image,Rectangle rect){DrawImage(image,rect,Color.Cyan);}
        public void DrawImage(Image image,Rectangle rect,int colorKey){DrawImage(image,rect,Color.FromArgb(colorKey));}
        public void DrawImage(Image image,Rectangle rect,Color colorKey)
        {
            if(image==null||rect.Width<=0||rect.Height<=0)return;
            using(var attributes=new ImageAttributes())
            {
                attributes.SetColorKey(colorKey,colorKey);
                graphics.DrawImage(image,rect,0,0,image.Width,image.Height,GraphicsUnit.Pixel,attributes);
            }
        }
        static readonly Dictionary<int,Bitmap> icons=new Dictionary<int,Bitmap>();
        static readonly HashSet<int> requested=new HashSet<int>();
        internal static Bitmap PortalBitmap(int id)
        {
            if(id>0&&id<=65535)id|=0x06000000;
            if((id>>24)!=6)return null;
            if(icons.TryGetValue(id,out var icon))return icon;
            if(requested.Count<512&&requested.Add(id))DecalHost.Output.WriteLine("GETHUDART\t"+id);
            return null;
        }
        public void DrawPortalImage(int id,Rectangle rect)
        {
            var image=PortalBitmap(id);
            if(image!=null && rect.Width>0 && rect.Height>0)graphics.DrawImage(image,rect);
        }
        public void DrawPortalImage(int id,Rectangle source,Rectangle destination)
        {
            DrawPortalImage(id,255,source,destination);
        }
        public void DrawPortalImage(int id,int alpha,Rectangle source,Rectangle destination)
        {
            var image=PortalBitmap(id);
            if(image==null || source.Width<=0 || source.Height<=0 || destination.Width<=0 || destination.Height<=0 || alpha<=0)return;
            if(alpha>=255)
                graphics.DrawImage(image,destination,source,GraphicsUnit.Pixel);
            else using(var attributes=DxTexture.Tint(Color.FromArgb(alpha,Color.White)))
                graphics.DrawImage(image,destination,source.X,source.Y,source.Width,source.Height,GraphicsUnit.Pixel,attributes);
        }
        public void TilePortalImage(int id,Rectangle destination)
        {
            var image=PortalBitmap(id);
            if(image!=null)TilePortalImage(id,new Rectangle(Point.Empty,image.Size),destination);
        }
        public void TilePortalImage(int id,Rectangle source,Rectangle destination)
        {
            var image=PortalBitmap(id);
            if(image==null || source.Width<=0 || source.Height<=0 || destination.Width<=0 || destination.Height<=0)return;
            if(!new Rectangle(Point.Empty,image.Size).Contains(source))return;
            using(var brush=new TextureBrush(image,WrapMode.Tile,source))
            {
                brush.TranslateTransform(destination.X,destination.Y);
                graphics.FillRectangle(brush,destination);
            }
        }
        internal static void ReceiveArt(string[] fields)
        {
            if(fields.Length!=5||!int.TryParse(fields[1],out var id)||!requested.Contains(id)||icons.ContainsKey(id)||
                !int.TryParse(fields[2],out var w)||w<1||w>256||!int.TryParse(fields[3],out var h)||h<1||h>256)return;
            byte[] pixels=Convert.FromBase64String(fields[4]);
            if(pixels.Length!=w*h*4)return;
            var image=new Bitmap(w,h,System.Drawing.Imaging.PixelFormat.Format32bppArgb);
            var data=image.LockBits(new Rectangle(0,0,w,h),System.Drawing.Imaging.ImageLockMode.WriteOnly,image.PixelFormat);
            try{Marshal.Copy(pixels,0,data.Scan0,pixels.Length);}
            finally{image.UnlockBits(data);}
            icons.Add(id,image);
            ++Service.PortalRevision;
            global::Decal.Interop.Render.RenderService.Instance.TileReady(id);
        }
        public void Dispose()
        {
            if(Lost)return;
            Lost=true;EndText();graphics?.Dispose();Surface?.Dispose();if(this is Hud hud)hud.Enabled=false;
        }
    }
    public class Hud : HudRenderTarget
    {
        private int alpha=255;
        byte[] lastPixels;
        byte[] sourcePixels;
        Size sourceSize;
        string encodedPixels;
        Rectangle lastRegion;
        int lastAlpha;
        // Compare the normalized, tightly packed GDI bitmap before allocating or compressing a frame.
        [DllImport("msvcrt.dll", CallingConvention=CallingConvention.Cdecl, ExactSpelling=true)]
        internal static extern int memcmp(IntPtr current,byte[] previous,UIntPtr count);
        static int nextId;
        internal static int AllocateSurfaceId()=>--nextId;
        internal readonly int SurfaceId=AllocateSurfaceId();
        internal static readonly System.Collections.Generic.Dictionary<int,Hud> Active=new System.Collections.Generic.Dictionary<int,Hud>();
        public int Alpha {set{int next=Math.Max(0,Math.Min(255,value));if(alpha!=next){alpha=next;Dirty=true;}}}
        public bool Enabled
        {
            get { return !Lost && Active.ContainsKey(SurfaceId); }
            set
            {
                if(value&&!Lost)Active[SurfaceId]=this;
                else {Active.Remove(SurfaceId);lastPixels=null;sourcePixels=null;encodedPixels=null;}
            }
        }
        internal object Frame(bool force)
        {
            BeginRender();
            double scale=Math.Min(1,512.0/Math.Max(Surface.Width,Surface.Height));
            int w=Math.Max(1,(int)(Surface.Width*scale)),h=Math.Max(1,(int)(Surface.Height*scale));
            // GoArrow paints its whole HUD again even when the arrow and text did not change.
            // Compare at source resolution only when the snapshot fits the existing wire limit.
            if(scale==1)
            {
                var size=Surface.Size;
                var bits=Surface.LockBits(new Rectangle(Point.Empty,size),System.Drawing.Imaging.ImageLockMode.ReadOnly,Surface.PixelFormat);
                try
                {
                    int length=w*h*4;
                    if(bits.Stride==w*4)
                    {
                        if(sourceSize==size && encodedPixels!=null && memcmp(bits.Scan0,sourcePixels,(UIntPtr)(uint)length)==0)
                            return Present(w,h,force);
                        sourceSize=Size.Empty;
                        if(sourcePixels==null || sourcePixels.Length!=length)sourcePixels=new byte[length];
                        Marshal.Copy(bits.Scan0,sourcePixels,0,length);
                    }
                    else sourcePixels=null;
                }
                finally{Surface.UnlockBits(bits);}
            }
            else sourcePixels=null;
            sourceSize=Size.Empty;
            using(var copy=new Bitmap(w,h,System.Drawing.Imaging.PixelFormat.Format32bppArgb))
            {
                using(var g=Graphics.FromImage(copy))g.DrawImage(Surface,0,0,w,h);
                var data=copy.LockBits(new Rectangle(0,0,w,h),System.Drawing.Imaging.ImageLockMode.ReadOnly,copy.PixelFormat);
                int length=w*h*4;
                bool changed;
                try
                {
                    changed=lastPixels==null || lastPixels.Length!=length ||
                        memcmp(data.Scan0,lastPixels,(UIntPtr)(uint)length)!=0;
                    if(changed)
                    {
                        if(lastPixels==null || lastPixels.Length!=length)lastPixels=new byte[length];
                        Marshal.Copy(data.Scan0,lastPixels,0,length);
                    }
                }
                finally{copy.UnlockBits(data);}
                if(changed || encodedPixels==null)
                    using(var stream=new System.IO.MemoryStream())
                    {
                        using(var gzip=new System.IO.Compression.GZipStream(stream,System.IO.Compression.CompressionMode.Compress,true))
                            gzip.Write(lastPixels,0,length);
                        encodedPixels=Convert.ToBase64String(stream.ToArray());
                    }
                if(sourcePixels!=null)sourceSize=Surface.Size;
                return Present(w,h,force||changed);
            }
        }
        object Present(int w,int h,bool force)
        {
            if(!force && lastRegion==Region && lastAlpha==alpha)return null;
            lastRegion=Region;
            lastAlpha=alpha;
            return new {title="Plugin HUD",w=Surface.Width,h=Surface.Height,x=Region.X,y=Region.Y,bw=w,bh=h,alpha,
                pixels=encodedPixels};
        }
        internal void Input(string[] f)
        {
            if(f[3]=="close"){Enabled=false;return;}
            if(f.Length!=7||!int.TryParse(f[4],out var x)||!int.TryParse(f[5],out var y)||!int.TryParse(f[6],out var flags))return;
            bool absolute=f[3].StartsWith("absolute-",StringComparison.Ordinal);
            string action=absolute?f[3].Substring(9):f[3];
            short msg;
            switch(action){
                case "down":msg=(short)(flags==2?516:513);break;
                case "up":msg=(short)(flags==2?517:514);break;
                case "move":msg=512;break;
                case "wheel":msg=522;break;
                default:return;
            }
            CoreManager.Current.Mouse(msg,flags,absolute?x:Region.X+x,absolute?y:Region.Y+y);
        }
    }
    public enum D3DShape { HorizontalArrow,VerticalArrow,Ring,Cylinder,Sphere,Cube,TiltedCube }
    public enum D3DTextType {Text2D,Text3D}
    public class D3DObj : DisposableByRefObject
    {
        static int serial;
        readonly int handle=++serial;
        readonly int player;
        int color;
        string shape,label;
        bool coordinateAnchor;
        float latitude,longitude,altitude,lookLat,lookLon,lookAlt;
        bool tilt;
        int target,icon,overlay;
        string iconFile,encodedArt;
        float scaleX=1,scaleY=1,scaleZ=1,anchorX,anchorY,anchorZ,orbitRadius,orbitPeriod,phase;
        bool billboard;
        bool visible,disposed,auto;
        float height,period,spinPeriod;
        internal D3DObj(int target=0,int color=0)
        {this.target=target;this.color=color;player=CoreManager.Current.CharacterFilter.Id;}
        internal D3DObj(float lat,float lon,float alt,string shape,int color,string text=null):this(0,color)
        {
            latitude=lookLat=lat;longitude=lookLon=lon;altitude=lookAlt=alt;
            coordinateAnchor=true;this.shape=shape;label=text;Visible=true;
        }
        public int Color {set{color=value;Publish();}}
        public void OrientToCoords(float lat,float lon,float alt,bool verticalTilt)
        {lookLat=lat;lookLon=lon;lookAlt=alt;tilt=verticalTilt;billboard=false;Publish();}
        public float Size {get;private set;}=1;
        public float ScaleX {get=>scaleX;set{scaleX=value;Publish();}}
        public float ScaleY {get=>scaleY;set{scaleY=value;Publish();}}
        public float ScaleZ {get=>scaleZ;set{scaleZ=value;Publish();}}
        public float ROrbit {set{orbitRadius=value;Publish();}}
        public float POrbit {set{orbitPeriod=value;Publish();}}
        public float AnimationPhaseOffset {set{phase=value;Publish();}}
        public void OrientToCamera(bool verticalTilt){billboard=true;tilt=verticalTilt;Publish();}
        public void Anchor(int id,float height,float x,float y,float z)
        {
            target=id;coordinateAnchor=false;anchorX=x;anchorY=y;anchorZ=z+height;Publish();
        }
        public void Anchor(float lat,float lon,float alt)
        {
            coordinateAnchor=true;target=0;latitude=lat;longitude=lon;altitude=alt;Publish();
        }
        public void SetShape(D3DShape value)
        {
            if(value!=D3DShape.Cube && value!=D3DShape.Ring && value!=D3DShape.VerticalArrow)
            {Companion.Unsupported("3D shape "+value);return;}
            shape=value.ToString();label=null;Publish();
        }
        public void SetText(string value)=>SetText(D3DTextType.Text2D,value,"Arial",0);
        public void SetText(string value,string font)=>SetText(D3DTextType.Text2D,value,font,0);
        public void SetText(string value,string font,int options)=>SetText(D3DTextType.Text2D,value,font,options);
        public void SetText(D3DTextType type,string text,string font,int options)
        {
            shape="Text";label=text;
            if(type==D3DTextType.Text2D)billboard=true;
            Publish();
        }
        public void SetIcon(int value)=>SetIcon(value,0);
        public void SetIcon(int value,int above){shape="Icon";icon=value;overlay=above;iconFile=null;Publish();}
        public void SetIcon(string value){shape="Icon";iconFile=value;encodedArt=null;icon=overlay=0;Publish();}
        public void Scale(float value){Size=scaleX=scaleY=scaleZ=value;Publish();}
        public bool Autoscale {set{auto=value;Publish();}}
        public float HBounce {set{height=value;Publish();}}
        public float PBounce {set{period=value;Publish();}}
        public float PSpin {set{spinPeriod=value;Publish();}}
        public bool Visible {get=>visible&&!disposed;set{if(value==visible)return;visible=value;if(value)Publish();else Remove();}}
        void Publish()
        {
            if(disposed||!visible||player==0)return;
            if(!coordinateAnchor && target==0)return;
            if(coordinateAnchor || (shape!=null && shape!="Icon" && shape!="VerticalArrow"))
            {
                string content=shape=="Icon"?icon.ToString():label;
                string encoded=String.IsNullOrEmpty(content)?"-":Convert.ToBase64String(System.Text.Encoding.UTF8.GetBytes(content.Substring(0,Math.Min(128,content.Length))));
                DecalHost.Output.WriteLine(string.Format(System.Globalization.CultureInfo.InvariantCulture,
                    "COORDMARK\t{0}\t{1}\t{2}\t{3:R}\t{4:R}\t{5:R}\t{6:R}\t{7:R}\t{8:R}\t{9:R}\t{10:R}\t{11:R}\t{12}\t{13}\t{14}{15}",
                    player,handle,shape??"VerticalArrow",coordinateAnchor?latitude:anchorY,coordinateAnchor?longitude:anchorX,
                    coordinateAnchor?altitude:anchorZ,lookLat,lookLon,lookAlt,scaleX,scaleY,scaleZ,color,
                    billboard?(tilt?2:3):tilt?1:0,encoded,coordinateAnchor?"":"\t"+target));
                return;
            }
            if(shape=="Icon")
            {
                string art=icon.ToString();
                if(iconFile!=null&&System.IO.File.Exists(iconFile))
                {if(encodedArt==null)using(var bitmap=new Bitmap(iconFile))encodedArt=PluginToolbar.ViewArt(new VirindiViewService.ACImage(bitmap));art=encodedArt;}
                DecalHost.Output.WriteLine(String.Format(System.Globalization.CultureInfo.InvariantCulture,
                    "ICONMARK\t{0}\t{1}\t{2}\t{3}\t{4}\t{5}\t{6}\t{7}\t{8}\t{9}\t{10}\t{11}\t{12}\t{13}\t{14}",player,handle,target,art,overlay,scaleX,scaleY,scaleZ,anchorX,anchorY,anchorZ,orbitRadius,orbitPeriod,phase,billboard?1:0));
                return;
            }
            DecalHost.Output.WriteLine(String.Format(System.Globalization.CultureInfo.InvariantCulture,
                "MARK\t{0}\t{1}\t{2}\t{3}\t{4}\t{5}\t{6}\t{7}{8}",player,handle,target,color,Size,height,period,auto?1:0,
                spinPeriod==0?"":"\t"+spinPeriod.ToString("R",System.Globalization.CultureInfo.InvariantCulture)));
        }
        void Remove(){if(!disposed&&player!=0)DecalHost.Output.WriteLine("UNMARK\t"+player+"\t"+handle);}
        protected override void Dispose(bool userCalled)
        {
            if(visible)Remove();
            disposed=true;
            base.Dispose(userCalled);
        }
    }
    public class D3DService
    {
        public D3DObj NewD3DObj(){return new D3DObj();}
        public D3DObj MarkObjectWith3DText(int target,string text,string font,int options)
        {
            var result=new D3DObj(target,-1);
            result.SetText(D3DTextType.Text3D,text,font,options);
            result.Visible=true;
            return result;
        }
        public D3DObj MarkObjectWithIcon(int target,int icon)
        {
            var result=new D3DObj(target,-1);
            result.SetIcon(icon);result.Visible=true;
            return result;
        }
        public D3DObj MarkCoordsWithIcon(float lat,float lon,float alt,int icon)
        {
            var result=new D3DObj();
            result.SetIcon(icon);result.Anchor(lat,lon,alt);result.OrientToCamera(true);result.Visible=true;
            return result;
        }
        public D3DObj MarkObjectWithShape(int target,D3DShape shape,int color)
        {
            if(shape==D3DShape.VerticalArrow)return new D3DObj(target,color);
            if(shape==D3DShape.Cube||shape==D3DShape.Ring)
            {
                var result=new D3DObj(target,color);
                result.SetShape(shape);
                return result;
            }
            Companion.Unsupported("3D shape "+shape);
            return new D3DObj();
        }
        public D3DObj PointToObject(int target,int color)
        {
            var marker=new D3DObj(target,color){Visible=true};
            return marker;
        }
        public D3DObj MarkCoordsWithShape(float x,float y,float z,D3DShape shape,int color)
        {
            if(shape==D3DShape.VerticalArrow||shape==D3DShape.Ring||shape==D3DShape.Cube)
                return new D3DObj(x,y,z,shape.ToString(),color);
            Companion.Unsupported("3D shape "+shape);return new D3DObj();
        }
        public D3DObj MarkCoordsWith3DText(float lat,float lon,float alt,string text,string font,int options)
        {return new D3DObj(lat,lon,alt,"Text",-1,text);}
    }
}
