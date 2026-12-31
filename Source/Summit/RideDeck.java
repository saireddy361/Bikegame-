package com.epicgames.unreal;

import android.app.*;
import android.content.*;
import android.widget.*;
import android.view.*;
import android.media.*;
import android.net.Uri;
import java.util.*;
import java.util.concurrent.*;
import org.json.*;
import java.io.*;

final class RideDeck {
    final Activity a;
    final RideApple apple;
    final SharedPreferences prefs;
    final ConcurrentLinkedQueue<String> messages=new ConcurrentLinkedQueue<>();
    final ExecutorService files=Executors.newSingleThreadExecutor();
    volatile float[] mesh;
    final int[] setup={0,0,2,4,180,85,100,200,5,100,0,0,0,0,0,0,0,0,0,0};
    final String[] models={"Street","Touring","Retro","Imported"};
    final String[] colors={"Ember","Cobalt","Pearl","Jade","Carbon","Gold"};
    final String[] loops={"Idle","Low revs","Mid revs","High revs","Overrun"};
    final MediaPlayer[] bank=new MediaPlayer[5];
    final boolean[] ready=new boolean[5];
    final ArrayList<Uri> list=new ArrayList<>();
    MediaPlayer song;
    boolean prepared,want,local,paused,closed;
    int current,volume,revision,exhaust;
    float level=.7f,previous=-1;
    String title="",album="";
    AlertDialog dialog;
    LinearLayout body;
    TextView now;
    int dp(int px){return Math.round(px*a.getResources().getDisplayMetrics().density);}
    void say(String s){Toast.makeText(a,s,Toast.LENGTH_SHORT).show();}
    RideDeck(Activity activity){
        a=activity;
        prefs=a.getSharedPreferences("summit.deck",0);
        for(int i=0;i<setup.length;i++)setup[i]=prefs.getInt("s"+i,setup[i]);
        exhaust=prefs.getInt("exhaust",78);volume=prefs.getInt("volume",60);
        local=prefs.getBoolean("local",true);
        apple=new RideApple(this);
        try{
            JSONArray songs=new JSONArray(prefs.getString("queue","[]"));
            for(int i=0;i<songs.length();i++)list.add(Uri.parse(songs.getString(i)));
        }catch(Exception ignored){}
        current=Math.min(prefs.getInt("track",0),Math.max(0,list.size()-1));
        send();
        messages.offer("N:"+prefs.getString("name","Rider"));
        for(int i=0;i<=5;i++){
            String uri=prefs.getString("file"+i,"");
            if(!uri.isEmpty())load(i,Uri.parse(uri));
        }
        if(local && !list.isEmpty()) play(current,false);
        else update();
    }
    void send(){
        StringBuilder out=new StringBuilder("S:");
        for(int v:setup)out.append(v).append(',');
        messages.offer(out.toString());
    }
    void save(){
        SharedPreferences.Editor edit=prefs.edit();
        for(int i=0;i<setup.length;i++)edit.putInt("s"+i,setup[i]);
        edit.putInt("exhaust",exhaust).putInt("volume",volume).putBoolean("local",local).putInt("track",current).apply();
        send();
    }
    void update(){
        if(apple.selected){apple.render();return;}
        String track=local?(list.isEmpty()?"Music":title):"Intercom";
        messages.offer("T:"+track);
        if(now!=null)now.setText(local?(list.isEmpty()?"Choose songs from your phone":(current+1)+" / "+list.size()+"   "+title+"   "+(want?"Playing":"Paused")+album):"Active Android media session");
    }
    void command(int key){
        if(key>=3){open(key);return;}
        if(key<0)return;
        if(apple.selected){apple.transport(key);return;}
        if(local){
            if(list.isEmpty()){open(4);return;}
            if(key!=1 || song==null)play(current+key-1,true);
            else {want=!want;sync();update();}
        } else {
            int code=new int[]{88,85,87}[key];
            AudioManager audio=(AudioManager)a.getSystemService(Context.AUDIO_SERVICE);
            for(int action:new int[]{0,1})audio.dispatchMediaKeyEvent(new KeyEvent(action,code));
        }
    }
    void sync(){
        if(song!=null && prepared){
            if(want && !paused && local) song.start();
            else if(song.isPlaying())song.pause();
        }
        for(int i=0;i<5;i++)if(ready[i]){
            if(paused)bank[i].pause();else bank[i].start();
        }
    }
    void stopSong(){
        if(song!=null)song.release();
        prepared=false;song=null;want=false;
    }
    void play(int index,boolean start){
        if(list.isEmpty())return;
        apple.disable();stopSong();local=true;want=start;
        current=Math.floorMod(index,list.size());save();
        Uri uri=list.get(current);
        title="Track "+(current+1);album="";update();
        final MediaPlayer m=new MediaPlayer();song=m;
        m.setOnPreparedListener(p->{
            if(song!=p)return;
            prepared=true;p.setVolume(level,level);sync();update();
        });
        m.setOnCompletionListener(p->{if(song==p)play(current+1,true);});
        m.setOnErrorListener((p,x,y)->{if(song==p){stopSong();update();say("Unable to play track");}return true;});
        // Resolve document metadata away from the UI thread.
        files.execute(()->{
            String label=null;
            try(android.database.Cursor c=a.getContentResolver().query(uri,new String[]{"_display_name"},null,null,null)){
                if(c!=null && c.moveToFirst())label=c.getString(0);
            }catch(Exception ignored){}
            String details="";
            MediaMetadataRetriever reader=new MediaMetadataRetriever();
            try{
                reader.setDataSource(a,uri);
                String songName=reader.extractMetadata(MediaMetadataRetriever.METADATA_KEY_TITLE);
                String artist=reader.extractMetadata(MediaMetadataRetriever.METADATA_KEY_ARTIST);
                String record=reader.extractMetadata(MediaMetadataRetriever.METADATA_KEY_ALBUM);
                if(songName!=null && !songName.trim().isEmpty())label=songName;
                if(artist!=null)details+="\n"+artist;
                if(record!=null)details+="  •  "+record;
            }catch(Exception ignored){}finally{try{reader.release();}catch(Exception ignored){}}
            final String display=label,credit=details;
            a.runOnUiThread(()->{
                if(song!=m || closed)return;
                if(display!=null)title=display;
                album=credit;update();
                try{m.setDataSource(a,uri);m.prepareAsync();}
                catch(Exception e){stopSong();update();say("Select this track again");}
            });
        });
    }
    void load(int kind,Uri uri){
        if(kind==0){
            final int ticket=++revision;
            files.execute(()->{
                try(InputStream in=a.getContentResolver().openInputStream(uri)){
                    byte[] header=new byte[12];DataInputStream stream=new DataInputStream(in); stream.readFully(header);
                    int n=java.nio.ByteBuffer.wrap(header).order(java.nio.ByteOrder.LITTLE_ENDIAN).getInt(8);
                if(n<32||n>24*1024*1024)throw new IOException();
                    byte[] file=Arrays.copyOf(header,n);stream.readFully(file,12,n-12);
                    float[] tris=new RideGlb().parse(file);
                    a.runOnUiThread(()->{
                        if(closed||revision!=ticket)return;
                        mesh=tris;messages.offer("M:1");
                        if(!uri.toString().equals(prefs.getString("file0",""))){
                            selectImported();say("Model loaded • adjust in Fit");
                        }
                        prefs.edit().putString("file0",uri.toString()).apply();
                    });
                }catch(Exception ex){a.runOnUiThread(()->say("Choose an uncompressed GLB under 24 MB and 100k triangles"));}
            });
            return;
        }
        final int i=kind-1;
        releaseLoop(i);
        MediaPlayer p=new MediaPlayer();bank[i]=p;
        p.setOnPreparedListener(m->{
            if(bank[i]!=m)return;
            ready[i]=true;m.setLooping(true);m.setVolume(0,0);
            prefs.edit().putString("file"+kind,uri.toString()).apply();sync();
        });
        p.setOnErrorListener((m,x,y)->{if(m==bank[i]){releaseLoop(i);say("Cannot decode loop");}return true;});
        try{p.setDataSource(a,uri);p.prepareAsync();}
        catch(Exception e){releaseLoop(i);say("Select an accessible WAV or Ogg file");}
    }
    void releaseLoop(int i){
        if(bank[i]!=null)bank[i].release();
        ready[i]=false;bank[i]=null;
    }
    final float[] center={1200,3200,6000,9600,4600};
    final float[] gain=new float[5];
    void mix(float rpm,float gas){
        if(closed||paused)return;
        float target=volume*.01f*(1-.46f*gas);
        level+=(target-level)*(target<level?.55f:.16f);
        if(prepared)song.setVolume(level,level);
        Arrays.fill(gain,0);
        int band=rpm<3200?0:rpm<6000?1:2;
        float t=Math.max(0,Math.min(1,(rpm-center[band])/(center[band+1]-center[band])));
        gain[4]=(1-gas)*Math.max(0,Math.min(1,(rpm-1800)/1500));
        gain[band]=(1-t)*(1-gain[4]);gain[band+1]=t*(1-gain[4]);
        float stock=1;
        for(int i=0;i<5;i++)if(ready[i]){
            try{
                float v=exhaust*.01f*.56f*(float)Math.sqrt(gain[i]);
                bank[i].setVolume(v,v);
                if(v>0)bank[i].setPlaybackParams(new PlaybackParams().setSpeed(Math.max(.65f,Math.min(1.55f,rpm/center[i]))));
                stock-=gain[i];
            }catch(RuntimeException e){releaseLoop(i);}
        }
        float value=exhaust*.01f*(float)Math.sqrt(Math.max(0,stock));
        if(Math.abs(value-previous)>.001f){messages.offer("V:"+value);previous=value;}
    }
    void close(){
        apple.suspend();
        closed=true;files.shutdownNow();stopSong();
        for(int i=0;i<5;i++)releaseLoop(i);
    }
    void pick(int kind){
        if(dialog!=null)dialog.dismiss();
        Intent intent=new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
            .setType(kind==0?"*/*":"audio/*").addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION|Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        if(kind==6)intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE,true);
        try{a.startActivityForResult(intent,27100+kind);}
        catch(Exception e){say("No document picker available");}
    }
    void result(int kind,Intent data){
        if(data==null)return;
        ClipData clip=data.getClipData();
        int n=kind==6 && clip!=null?Math.min(64,clip.getItemCount()):1;
        int first=list.size();
        for(int i=0;i<n;i++){
            Uri u=clip==null?data.getData():clip.getItemAt(i).getUri();
            if(u==null||!"content".equals(u.getScheme()))continue;
            if(kind==6 && (list.size()>=64||list.contains(u)))continue;
            try{a.getContentResolver().takePersistableUriPermission(u,Intent.FLAG_GRANT_READ_URI_PERMISSION);}
            catch(Exception ex){say("Access may expire after restart");}
            if(kind==6)list.add(u);else load(kind,u);
        }
        if(kind==6){
            prefs.edit().putString("queue",new JSONArray(list).toString()).apply();
            if(list.size()>first)play(first,true);else say("Already added or playlist full");
        }
    }

    // Android views use density-independent controls, including landscape phones.
    LinearLayout row(){
        LinearLayout l=new LinearLayout(a);l.setOrientation(LinearLayout.HORIZONTAL);
        body.addView(l,-1,-2);return l;
    }
    TextView label(String s){
        TextView t=new TextView(a);t.setText(s);t.setTextColor(0xff99ebd4);
        t.setTextSize(16);t.setPadding(dp(9),dp(12),dp(9),dp(5));body.addView(t);return t;
    }
    Button btn(LinearLayout r,String s,Runnable action){
        Button b=new Button(a);b.setText(s);b.setAllCaps(false);b.setTextSize(14);
        b.setTextColor(0xfff4f8fb);b.setBackgroundColor(0xff253e50);
        LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(0,dp(50),1);lp.setMargins(dp(3),dp(3),dp(3),dp(3));
        r.addView(b,lp);b.setOnClickListener(v->action.run());return b;
    }
    void range(String name,int slot,int min,int max,String unit){
        int initial=slot==-2?exhaust:slot<0?volume:setup[slot];
        TextView t=label(name+"   "+initial+unit);
        SeekBar bar=new SeekBar(a);bar.setMax(max-min);bar.setProgress(initial-min);
        body.addView(bar,-1,dp(44));
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener(){
            public void onProgressChanged(SeekBar b,int p,boolean user){
                int n=min+p;t.setText(name+"   "+n+unit);
                if(slot==-2)exhaust=n;else if(slot<0)volume=n;else setup[slot]=n;
            }
            public void onStartTrackingTouch(SeekBar b){}
            public void onStopTrackingTouch(SeekBar b){save();}
        });
    }
    void cycle(LinearLayout r,String name,int i){
        Button b=btn(r,name+" • "+colors[setup[i]],()->{});
        b.setOnClickListener(v->{setup[i]=(setup[i]+1)%colors.length;b.setText(name+" • "+colors[setup[i]]);save();});
    }
    void selectImported(){
        if(setup[0]!=3)prefs.edit().putString("preset"+setup[0],new JSONArray(toList()).toString()).apply();
        setup[0]=3;
        Arrays.fill(setup,9,20,0);
        setup[9]=100;
        save();
    }
    void select(int id){
        if(id==3 && mesh==null){pick(0);return;}
        int[][] defaults={{180,85,100},{155,110,82},{140,67,115},{180,85,100}};
        prefs.edit().putString("preset"+setup[0],new JSONArray(toList()).toString()).apply();
        setup[0]=id;
        System.arraycopy(defaults[id],0,setup,4,3);
        try{
            JSONArray values=new JSONArray(prefs.getString("preset"+id,"[]"));
            if(values.length()==setup.length)for(int i=1;i<setup.length;i++)setup[i]=values.getInt(i);
        }catch(Exception ignored){}
        save();page(3);
    }
    ArrayList<Integer> toList(){
        ArrayList<Integer> values=new ArrayList<>();for(int v:setup)values.add(v);return values;
    }
    void app(String pkg){
        try{
            Intent i=a.getPackageManager().getLaunchIntentForPackage(pkg);
            if(i==null){say("Install the music app first");return;}
            if(!RideApple.PACKAGE.equals(pkg))apple.disable();
            stopSong();local=false;save();update();dialog.dismiss();a.startActivity(i);
        }catch(Exception e){say("Open the music app manually");}
    }
    void open(int tab){
        if(dialog!=null && dialog.isShowing())return;
        messages.offer("P:1");
        LinearLayout panel=new LinearLayout(a);panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackgroundColor(0xff101e2a);panel.setPadding(dp(8),dp(6),dp(8),dp(8));
        body=panel;
        LinearLayout nav=row();
        String[] tabs={"Bike","Music","Fit","Sound"};
        for(int i=0;i<tabs.length;i++){final int t=i+3;btn(nav,tabs[i],()->page(t));}
        btn(nav,"Ride",()->dialog.dismiss()).setBackgroundColor(0xff087864);
        ScrollView scroll=new ScrollView(a);panel.addView(scroll,-1,-2);
        body=new LinearLayout(a);body.setOrientation(LinearLayout.VERTICAL);scroll.addView(body);
        dialog=new AlertDialog.Builder(a).setView(panel).create();
        dialog.setOnDismissListener(d->{save();now=null;apple.clearPanel();messages.offer("P:0");});
        page(tab);dialog.show();
        dialog.getWindow().setLayout(Math.min(dp(730),(int)(a.getResources().getDisplayMetrics().widthPixels*.94)),ViewGroup.LayoutParams.WRAP_CONTENT);
    }
    void page(int tab){
        apple.clearPanel();
        body.removeAllViews();now=null;((ScrollView)body.getParent()).scrollTo(0,0);
        if(tab==3){
            label("SUMMIT    /    "+models[setup[0]]+"    •    Tap a finish to cycle colors");
            LinearLayout r=row();
            for(int i=0;i<4;i++){final int id=i;Button b=btn(r,models[i],()->select(id));if(i==setup[0])b.setBackgroundColor(0xff087864);}
            r=row();cycle(r,"Paint",1);cycle(r,"Helmet",2);cycle(r,"Suit",3);
            r=row();
            EditText name=new EditText(a);name.setSingleLine();name.setTextColor(-1);
            name.setText(prefs.getString("name","Rider"));name.setFilters(new android.text.InputFilter[]{new android.text.InputFilter.LengthFilter(24)});
            r.addView(name,new LinearLayout.LayoutParams(0,dp(48),2));
            btn(r,"Save name",()->{
                String n=name.getText().toString().trim();
                if(n.isEmpty())return;
                prefs.edit().putString("name",n).apply();messages.offer("N:"+n);say("Saved");
            });
            range("Speed limit",4,60,240," km/h");range("Torque",5,25,160," Nm");range("Handling",6,50,160,"%");
            range("Tilt sensitivity",7,50,400,"%");range("Tilt dead zone",8,0,30,"%");
        }else if(tab==4){
            LinearLayout source=row();
            btn(source,"Apple Music",()->{apple.enable();page(4);}).setBackgroundColor(apple.selected?0xffbe2446:0xff253e50);
            btn(source,"Local",()->{apple.disable();local=true;save();page(4);}).setBackgroundColor(local?0xff087864:0xff253e50);
            btn(source,"Phone player",()->{apple.disable();stopSong();local=false;save();page(4);});
            if(apple.selected){apple.build();return;}
            now=label("");update();
            LinearLayout r=row();btn(r,"Add songs",()->pick(6));
            r=row();btn(r,"Previous",()->command(0));btn(r,"Play / pause",()->command(1));btn(r,"Next",()->command(2));
            range("Exhaust",-2,0,100,"%");range("Local volume", -1,0,100,"%");
            label("Open an app, start a song, then return to use the phone player controls.");
            r=row();btn(r,"Spotify",()->app("com.spotify.music"));
            if(!list.isEmpty()){
                label("Local queue • removing an entry keeps the original file");
                for(int i=0;i<list.size();i++){
                    final int id=i; r=row();
                    String path=list.get(i).getLastPathSegment();
                    String text=path==null?"Track "+(i+1):path.substring(path.lastIndexOf('/')+1);
                    btn(r,(i+1)+"   "+text,()->play(id,true));
                    btn(r,"Remove",()->{
                        if(current==id)stopSong();
                        list.remove(id);
                        if(current>id)current--;
                        current=Math.max(0,Math.min(current,list.size()-1));
                        prefs.edit().putString("queue",new JSONArray(list).toString()).apply();
                        if(song==null){title="Select a track";album="";}save();page(4);
                    });
                }
            }
        }else if(tab==5){
            label("Static GLB 2.0 • 24 MB / 100k triangles • single paint finish");
            LinearLayout r=row();btn(r,"Import GLB",()->pick(0));
            btn(r,"Reset alignment",()->{Arrays.fill(setup,9,20,0);setup[9]=100;save();page(5);});
            range("Imported scale",9,50,180,"%");range("Model yaw",10,-180,180,"°");
            String[] names={"Model forward","Model height","Seat forward","Seat height","Axles and bars","Headlight forward","Headlight height","Exhaust forward","Exhaust height"};
            for(int i=0;i<names.length;i++){int m=i==4?12:40;range(names[i],i+11,-m,m," cm");}
        }else{
            range("Exhaust",-2,0,100,"%");label("EXHAUST    /    Choose clean WAV or Ogg loops. Empty slots use the night ride recording.");
            for(int i=0;i<5;i++){
                final int id=i;
                LinearLayout r=row();
                btn(r,loops[i]+"   "+(ready[i]?"Custom":"Stock"),()->pick(id+1));
                btn(r,"Restore stock",()->{releaseLoop(id);prefs.edit().remove("file"+(id+1)).apply();page(6);});
            }
        }
    }
}
