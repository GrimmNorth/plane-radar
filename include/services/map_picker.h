#pragma once
// Shared by the settings page and the WiFi setup page: a "pick on a map"
// button for the latitude/longitude fields. Leaflet and the OpenStreetMap
// tiles load in the visitor's browser, and only when the button is pressed.
// The button carries the CSS selectors of the two inputs in data-lat/data-lon;
// this tail goes straight after it.
namespace services::map_picker {

constexpr char kTail[] = R"HTML(<div id=map style="display:none;height:300px;border-radius:11px;margin-top:10px"></div>
<p class=hint id=maphint style="display:none">Tap the map or drag the pin, then Save. Map &copy; OpenStreetMap contributors.</p>
<script>
document.getElementById('mapbtn').onclick=function(){
const b=this,box=document.getElementById('map');
b.style.display='none';box.style.display='block';
document.getElementById('maphint').style.display='block';
const css=document.createElement('link');css.rel='stylesheet';
css.href='https://cdnjs.cloudflare.com/ajax/libs/leaflet/1.9.4/leaflet.min.css';
document.head.appendChild(css);
const js=document.createElement('script');
js.src='https://cdnjs.cloudflare.com/ajax/libs/leaflet/1.9.4/leaflet.min.js';
js.onerror=function(){box.textContent='Could not load the map. It needs an internet connection: join your home WiFi, then set the location again.';};
js.onload=function(){
const la=document.querySelector(b.dataset.lat),lo=document.querySelector(b.dataset.lon);
const at=[parseFloat(la.value)||0,parseFloat(lo.value)||0];
const m=L.map(box).setView(at,11);
L.tileLayer('https://tile.openstreetmap.org/{z}/{x}/{y}.png',{maxZoom:18,attribution:'&copy; <a href="https://www.openstreetmap.org/copyright">OpenStreetMap</a>'}).addTo(m);
const pin=L.marker(at,{draggable:true}).addTo(m);
const set=function(p){la.value=p.lat.toFixed(6);lo.value=p.lng.toFixed(6);};
pin.on('dragend',function(){set(pin.getLatLng());});
m.on('click',function(e){pin.setLatLng(e.latlng);set(e.latlng);});
};document.head.appendChild(js);};
</script>)HTML";

}  // namespace services::map_picker
