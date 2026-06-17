// IMX296 low-latency MONO viewer/logger (OpenCV + GStreamer) — Jetson Orin / JetPack 6.2
// Optimized for minimum preview delay:
//   * native GRAY8 pipeline (mono: no color path -> 1/3 data, no tint possible)
//   * single-buffer drop appsink (always newest frame)  * in-place 1-channel processing
// Quality: embedded measured IMX296-mono lens-shading correction + unsharp mask + optional CLAHE.
// Build: make    Keys: r=record  s=snapshot  q/ESC=quit
#include <opencv2/opencv.hpp>
#include <iostream>
#include <sstream>
#include <ctime>
#include <sys/stat.h>
#include <cstdlib>
using namespace cv;

// Measured IMX296 MONO lens-shading luminance grid, 16 cols x 12 rows.
// Source: raspberrypi/libcamera vc4/imx296_mono.json (rpi.alsc luminance_lut).
static const int LSC_COLS = 16, LSC_ROWS = 12;
static const float LSC_LUT[192] = {
1.308f,1.293f,1.228f,1.175f,1.139f,1.108f,1.092f,1.082f,1.082f,1.086f,1.097f,1.114f,1.149f,1.199f,1.279f,1.303f,
1.293f,1.249f,1.199f,1.162f,1.136f,1.109f,1.087f,1.077f,1.072f,1.081f,1.095f,1.103f,1.133f,1.172f,1.225f,1.282f,
1.251f,1.212f,1.186f,1.159f,1.129f,1.114f,1.102f,1.088f,1.088f,1.088f,1.095f,1.117f,1.123f,1.158f,1.198f,1.249f,
1.223f,1.192f,1.177f,1.163f,1.147f,1.139f,1.132f,1.112f,1.111f,1.107f,1.113f,1.118f,1.139f,1.155f,1.186f,1.232f,
1.207f,1.186f,1.171f,1.162f,1.168f,1.163f,1.153f,1.138f,1.129f,1.128f,1.132f,1.136f,1.149f,1.167f,1.189f,1.216f,
1.198f,1.186f,1.176f,1.176f,1.177f,1.185f,1.171f,1.157f,1.146f,1.144f,1.146f,1.149f,1.161f,1.181f,1.201f,1.221f,
1.203f,1.181f,1.176f,1.178f,1.191f,1.189f,1.188f,1.174f,1.159f,1.153f,1.158f,1.161f,1.169f,1.185f,1.211f,1.227f,
1.211f,1.179f,1.177f,1.187f,1.194f,1.196f,1.194f,1.187f,1.176f,1.169f,1.171f,1.171f,1.175f,1.189f,1.214f,1.226f,
1.219f,1.182f,1.184f,1.191f,1.195f,1.199f,1.197f,1.194f,1.188f,1.185f,1.179f,1.179f,1.182f,1.194f,1.212f,1.227f,
1.237f,1.192f,1.194f,1.194f,1.198f,1.199f,1.198f,1.197f,1.196f,1.193f,1.189f,1.189f,1.192f,1.203f,1.214f,1.231f,
1.282f,1.199f,1.199f,1.197f,1.199f,1.199f,1.192f,1.193f,1.193f,1.194f,1.196f,1.197f,1.206f,1.216f,1.228f,1.244f,
1.309f,1.236f,1.204f,1.203f,1.202f,1.194f,1.194f,1.188f,1.192f,1.192f,1.199f,1.201f,1.212f,1.221f,1.235f,1.247f
};

static std::string stamp(){ char b[32]; time_t t=time(0); strftime(b,sizeof b,"%Y%m%d_%H%M%S",localtime(&t)); return b; }

static std::string cap_pipeline(int w,int h,int fps,int s,const std::string& extra){
    std::ostringstream o;
    o<<"nvarguscamerasrc sensor-id="<<s<<" saturation=0 "<<extra
     <<" ! video/x-raw(memory:NVMM),width="<<w<<",height="<<h<<",framerate="<<fps<<"/1,format=NV12"
     <<" ! nvvidconv ! video/x-raw,format=GRAY8"
     <<" ! appsink drop=true max-buffers=1 sync=false";
    return o.str();
}
static bool open_writer(VideoWriter& vw,const std::string& path,int w,int h,int fps,std::string& mode){
    std::ostringstream o;
    o<<"appsrc ! video/x-raw,format=BGR ! videoconvert ! video/x-raw,format=BGRx ! nvvidconv"
     <<" ! video/x-raw(memory:NVMM),format=NV12 ! nvv4l2h264enc bitrate=8000000 insert-sps-pps=1"
     <<" ! h264parse ! mp4mux ! filesink location="<<path;
    if(vw.open(o.str(),CAP_GSTREAMER,0,(double)fps,Size(w,h),true)){ mode="HW-H264"; return true; }
    if(vw.open(path,VideoWriter::fourcc('m','p','4','v'),(double)fps,Size(w,h),true)){ mode="SW-mp4v"; return true; }
    return false;
}

int main(int argc,char**argv){
    int W=1456,H=1088,FPS=60,S=0,black=0; bool record=false,show=true,lsc=true; double duration=0;
    double lscStrength=1.0, sharp=1.0, sharpSigma=1.5, clipLimit=0;
    std::string extra="tnr-mode=2 tnr-strength=1.0 ee-mode=0 gainrange=\"1 8\" ispdigitalgainrange=\"1 1\" aeantibanding=1";
    const char* home=getenv("HOME"); std::string outdir=std::string(home?home:".")+"/imx296-camera/captures";
    for(int i=1;i<argc;i++){ std::string a=argv[i];
        auto nd=[&](double&v){ if(i+1<argc)v=atof(argv[++i]); };
        if(a=="--width"&&i+1<argc)W=atoi(argv[++i]);
        else if(a=="--height"&&i+1<argc)H=atoi(argv[++i]);
        else if(a=="--fps"&&i+1<argc)FPS=atoi(argv[++i]);
        else if(a=="--sensor"&&i+1<argc)S=atoi(argv[++i]);
        else if(a=="--outdir"&&i+1<argc)outdir=argv[++i];
        else if(a=="--duration")nd(duration);
        else if(a=="--argus"&&i+1<argc)extra=argv[++i];
        else if(a=="--no-lsc")lsc=false;
        else if(a=="--lsc-strength")nd(lscStrength);
        else if(a=="--black"&&i+1<argc)black=atoi(argv[++i]);
        else if(a=="--sharp")nd(sharp);
        else if(a=="--sharp-sigma")nd(sharpSigma);
        else if(a=="--clahe")clipLimit=2.0;
        else if(a=="--clip")nd(clipLimit);
        else if(a=="--record")record=true;
        else if(a=="--no-display")show=false;
        else if(a=="--help"){ std::cout<<"flags: --width --height --fps --sensor --record --duration --no-display\n"
            "       --no-lsc --lsc-strength X --black N --sharp A --sharp-sigma S --clahe --clip C --argus \"...\"\n"; return 0; }
    }
    mkdir(outdir.c_str(),0755);

    VideoCapture cap(cap_pipeline(W,H,FPS,S,extra),CAP_GSTREAMER);
    if(!cap.isOpened()){ std::cerr<<"ERROR: cannot open camera. Try: sudo systemctl restart nvargus-daemon\n"; return 1; }

    Mat gain;                                   // precomputed full-res LSC gain map (CV_32F)
    if(lsc){
        Mat lut(LSC_ROWS,LSC_COLS,CV_32F,(void*)LSC_LUT), up;
        resize(lut,up,Size(W,H),0,0,INTER_CUBIC);
        double mn,mx; minMaxLoc(up,&mn,&mx);
        up=up/mn;                               // normalize: image centre stays ~1.0 (keeps exposure)
        gain=1.0+(up-1.0)*lscStrength;          // strength dial
    }
    Ptr<CLAHE> clahe = clipLimit>0 ? createCLAHE(clipLimit,Size(8,8)) : Ptr<CLAHE>();

    VideoWriter vw; std::string wmode,recpath; bool rec=false;
    if(record){ recpath=outdir+"/imx296_"+stamp()+".mp4"; rec=open_writer(vw,recpath,W,H,FPS,wmode); std::cout<<"REC -> "<<recpath<<" ("<<wmode<<")\n"; }
    if(show){ namedWindow("IMX296",WINDOW_NORMAL); resizeWindow("IMX296",1280,960); }
    std::cout<<"GRAY8 mono "<<W<<"x"<<H<<"@"<<FPS<<"  LSC="<<(lsc?"on":"off")<<"(x"<<lscStrength<<")  sharp="<<sharp<<"\nArgus: "<<extra<<"\n";

    Mat frame,f32,blur,bgr,disp;
    long n=0; double freq=getTickFrequency(), t0=(double)getTickCount(), tlast=t0, fpsDisp=0, procMs=0;
    for(;;){
        if(!cap.read(frame)||frame.empty()){ std::cerr<<"read failed\n"; break; }
        if(frame.channels()==3) cvtColor(frame,frame,COLOR_BGR2GRAY);   // safety if backend gave BGR
        double p0=(double)getTickCount();
        if(black) subtract(frame,Scalar(black),frame);
        if(lsc){ frame.convertTo(f32,CV_32F); multiply(f32,gain,f32); f32.convertTo(frame,CV_8U); }
        if(clahe) clahe->apply(frame,frame);
        if(sharp>0){ GaussianBlur(frame,blur,Size(0,0),sharpSigma); addWeighted(frame,1.0+sharp,blur,-sharp,0,frame); }
        procMs=0.9*procMs+0.1*((double)getTickCount()-p0)/freq*1000.0;
        n++;
        if(n%15==0){ double now=(double)getTickCount(); fpsDisp=15.0/((now-tlast)/freq); tlast=now; }
        if(rec){ cvtColor(frame,bgr,COLOR_GRAY2BGR); vw.write(bgr); }
        if(show){
            cvtColor(frame,disp,COLOR_GRAY2BGR);
            std::ostringstream t; t<<W<<"x"<<H<<"  "<<format("%.1f",fpsDisp)<<"fps  proc "<<format("%.1f",procMs)
                                   <<"ms  "<<(rec?("REC "+wmode):std::string("live"))<<(lsc?"  LSC":"");
            putText(disp,t.str(),Point(12,34),FONT_HERSHEY_SIMPLEX,0.7,Scalar(0,0,0),4,LINE_AA);
            putText(disp,t.str(),Point(12,34),FONT_HERSHEY_SIMPLEX,0.7,rec?Scalar(0,255,0):Scalar(255,255,255),2,LINE_AA);
            imshow("IMX296",disp);
            int k=waitKey(1)&0xFF;
            if(k=='q'||k==27) break;
            else if(k=='r'){ if(!rec){ recpath=outdir+"/imx296_"+stamp()+".mp4"; rec=open_writer(vw,recpath,W,H,FPS,wmode); std::cout<<"REC start -> "<<recpath<<"\n"; } else { vw.release(); rec=false; std::cout<<"REC stop -> "<<recpath<<"\n"; } }
            else if(k=='s'){ std::string sp=outdir+"/imx296_"+stamp()+".png"; imwrite(sp,frame); std::cout<<"snapshot -> "<<sp<<"\n"; }
        }
        if(duration>0 && ((double)getTickCount()-t0)/freq>=duration) break;
    }
    if(rec){ vw.release(); std::cout<<"REC stop -> "<<recpath<<"\n"; }
    cap.release(); if(show) destroyAllWindows();
    std::cout<<"done: "<<n<<" frames, avg proc "<<format("%.1f",procMs)<<"ms\n"; return 0;
}
