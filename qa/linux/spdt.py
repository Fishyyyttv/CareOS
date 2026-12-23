# The same in Spotify's window, and what it brings in once somebody is logged in: for desk/spdt.txt; qa/linux/page.sh hands it over.
import urllib.request
get=lambda n: urllib.request.urlopen("http://10.0.2.100/py/"+n).read().decode()
EME="""const o=[];for(const k of ['com.widevine.alpha','org.w3.clearkey'])try{const a=await navigator.requestMediaKeySystemAccess(k,[{initDataTypes:['cenc'],audioCapabilities:[{contentType:'audio/mp4;codecs="mp4a.40.2"',robustness:''}]},{initDataTypes:['webm'],videoCapabilities:[{contentType:'video/webm;codecs="vp9"',robustness:''}]},{initDataTypes:['webm'],audioCapabilities:[{contentType:'audio/webm;codecs="opus"',robustness:''}]}]);const m=await a.createMediaKeys();const s=m.createSession();o.push(k+' '+!!s)}catch(e){o.push(k+' '+e)}return o.join('; ')"""
src=get("dcdm").replace("""[0]; exec(src)""","""[0].replace(' and "discord.com" in p["url"]',''); exec(src)""")
src=src.replace('for n,j in S: ev(n,j)','S=[("eme",EME)]+[x for x in S if x[0]!="clipboard"]+[("again",EME)]\nfor n,j in S: ev(n,j)')
exec(src)
