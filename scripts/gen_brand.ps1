# gen_brand.ps1 — Uygulama işaretinin dosya hâlleri: photon.ico (16–256 px), PNG ve SVG.
# Ölçüler src/ui/brand.cpp ile aynıdır (100 birimlik kare). Çıktı: assets\branding\
#   powershell -ExecutionPolicy Bypass -File scripts\gen_brand.ps1
$ErrorActionPreference = 'Stop'
$out = Join-Path (Split-Path $PSScriptRoot -Parent) 'assets\branding'
New-Item -ItemType Directory -Force -Path $out | Out-Null

Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System; using System.Collections.Generic; using System.Drawing; using System.Drawing.Drawing2D;
using System.Drawing.Imaging; using System.Globalization; using System.IO; using System.Text;
public static class PhotonBrand {
  static readonly double[] Deep={0.84,0.17,0.20}, Mid={1.0,0.46,0.17}, Hot={1.0,0.80,0.38}, Head={1.0,0.953,0.84};
  static double[] Mix(double[] a,double[] b,double t){ return new[]{a[0]+(b[0]-a[0])*t,a[1]+(b[1]-a[1])*t,a[2]+(b[2]-a[2])*t}; }
  static double[] Ramp(double t){ return t<0.6?Mix(Deep,Mid,t/0.6):Mix(Mid,Hot,(t-0.6)/0.4); }
  static Color C(double[] c){ return Color.FromArgb((int)(c[0]*255+0.5),(int)(c[1]*255+0.5),(int)(c[2]*255+0.5)); }
  static double Half(double t){ return 0.5*(1.5+14.5*Math.Pow(t,0.8)); }
  static double[] At(double a,double r){ return new[]{50+r*Math.Cos(a),50+r*Math.Sin(a)}; }
  const double A0=-15*Math.PI/180, A1=310*Math.PI/180, R=33;
  static void Mark(Graphics g,double x,double y,double s){
    double u=s/100; int n=320; Func<double[],PointF> P=p=>new PointF((float)(x+p[0]*u),(float)(y+p[1]*u));
    for(int i=0;i<n;i++){ double t0=i/(double)n,t1=Math.Min(1.0,(i+1.5)/n),a0=A0+(A1-A0)*t0,a1=A0+(A1-A0)*t1;
      using(var b=new SolidBrush(C(Ramp(t0)))) g.FillPolygon(b,new[]{P(At(a0,R+Half(t0))),P(At(a1,R+Half(t1))),P(At(a1,R-Half(t1))),P(At(a0,R-Half(t0)))}); }
    var h=P(At(A1,R)); float hr=(float)(11*u); using(var b=new SolidBrush(C(Head))) g.FillEllipse(b,h.X-hr,h.Y-hr,2*hr,2*hr);
  }
  // Simge: koyu karo üstünde işaret. Küçük boylarda işaret karoyu daha çok doldurur.
  public static Bitmap Tile(int px,bool tile){
    int k=px<=64?8:4,n=px*k; var big=new Bitmap(n,n,PixelFormat.Format32bppArgb);
    using(var g=Graphics.FromImage(big)){ g.SmoothingMode=SmoothingMode.AntiAlias; g.PixelOffsetMode=PixelOffsetMode.HighQuality;
      double fill=1.0;
      if(tile){ float m=n*(px<=24?0f:0.03f),s=n-2*m,r=s*0.46f; var p=new GraphicsPath();
        p.AddArc(m,m,r,r,180,90);p.AddArc(m+s-r,m,r,r,270,90);p.AddArc(m+s-r,m+s-r,r,r,0,90);p.AddArc(m,m+s-r,r,r,90,90);p.CloseFigure();
        using(var b=new LinearGradientBrush(new RectangleF(0,-1,n,n+2),Color.FromArgb(52,56,68),Color.FromArgb(17,18,23),90f)) g.FillPath(b,p);
        fill=px<=24?0.98:px<=48?0.9:0.82; }
      Mark(g,n*(1-fill)/2,n*(1-fill)/2,n*fill); }
    var o=new Bitmap(px,px,PixelFormat.Format32bppArgb);
    using(var g=Graphics.FromImage(o)){ g.InterpolationMode=InterpolationMode.HighQualityBicubic; g.PixelOffsetMode=PixelOffsetMode.HighQuality; g.CompositingMode=CompositingMode.SourceCopy;
      using(var ia=new ImageAttributes()){ ia.SetWrapMode(WrapMode.TileFlipXY); g.DrawImage(big,new Rectangle(0,0,px,px),0,0,n,n,GraphicsUnit.Pixel,ia); } }
    big.Dispose(); return o; }
  public static void Ico(string path){
    int[] sizes={16,20,24,32,40,48,64,128,256}; var png=new List<byte[]>();
    foreach(int s in sizes) using(var b=Tile(s,true)) using(var ms=new MemoryStream()){ b.Save(ms,ImageFormat.Png); png.Add(ms.ToArray()); }
    using(var w=new BinaryWriter(File.Create(path))){ w.Write((short)0);w.Write((short)1);w.Write((short)sizes.Length); int off=6+16*sizes.Length;
      for(int i=0;i<sizes.Length;i++){ byte d=(byte)(sizes[i]==256?0:sizes[i]); w.Write(d);w.Write(d);w.Write((byte)0);w.Write((byte)0);w.Write((short)1);w.Write((short)32);w.Write(png[i].Length);w.Write(off); off+=png[i].Length; }
      foreach(var p in png) w.Write(p); } }
  public static void Svg(string path){
    var ci=CultureInfo.InvariantCulture; var sb=new StringBuilder("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">\n"); int n=72;
    for(int i=0;i<n;i++){ double t0=i/(double)n,t1=Math.Min(1.0,(i+1.2)/n),a0=A0+(A1-A0)*t0,a1=A0+(A1-A0)*t1; var c=C(Ramp(t0));
      var q=new[]{At(a0,R+Half(t0)),At(a1,R+Half(t1)),At(a1,R-Half(t1)),At(a0,R-Half(t0))}; sb.AppendFormat(ci,"<path fill=\"#{0:X2}{1:X2}{2:X2}\" d=\"M",c.R,c.G,c.B);
      for(int k=0;k<4;k++) sb.AppendFormat(ci,"{0}{1:0.##} {2:0.##}",k==0?"":"L",q[k][0],q[k][1]); sb.Append("Z\"/>\n"); }
    var h=At(A1,R); var hc=C(Head); sb.AppendFormat(ci,"<circle cx=\"{0:0.##}\" cy=\"{1:0.##}\" r=\"11\" fill=\"#{2:X2}{3:X2}{4:X2}\"/>\n</svg>\n",h[0],h[1],hc.R,hc.G,hc.B); File.WriteAllText(path,sb.ToString()); }
}
'@
[PhotonBrand]::Ico((Join-Path $out 'photon.ico'))
[PhotonBrand]::Svg((Join-Path $out 'photon_mark.svg'))
foreach ($s in 256) {
    $b = [PhotonBrand]::Tile($s, $true); $b.Save((Join-Path $out "photon_$s.png")); $b.Dispose()
}
Get-ChildItem $out | Select-Object Name, Length
