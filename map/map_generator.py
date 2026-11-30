import folium
import sys

def generate_osm_map(log_file, output_html):
    m = folium.Map(location=[0, 0], zoom_start=2, tiles="OpenStreetMap")
    bounds = []
    with open(log_file, 'r') as f:
        for line in f:
            if '---' in line or not line.strip() or line.startswith('MAC Address'):
                continue
            parts = [p.strip() for p in line.split('|')]
            if len(parts) >= 11:
                vendor = parts[8]
                timestamp = parts[9].strip('[]') + " UTC"
                coords_str = parts[10]
            elif len(parts) == 10:
                vendor = None
                timestamp = parts[8].strip('[]') + " UTC"
                coords_str = parts[9]
            else:
                continue

            coords = coords_str.split(',')
            if len(coords) == 2:
                try:
                    lat = float(coords[0].strip())
                    lon = float(coords[1].strip())
                except ValueError:
                    continue
                mac = parts[0]
                rssi = parts[5]
                chan = parts[6]
                ssid = parts[7]
                vendor_html = f"<b>Vendor:</b> {vendor}<br>" if vendor else ""
                popup_text = f"<b>SSID:</b> {ssid}<br>{vendor_html}<b>MAC:</b> {mac}<br><b>RSSI:</b> {rssi}<br><b>Chan:</b> {chan}<br><b>Time:</b> {timestamp}"
                folium.Marker(
                    [lat, lon],
                    popup=popup_text,
                    tooltip=ssid
                ).add_to(m)
                bounds.append([lat, lon])
    if bounds:
        m.fit_bounds(bounds)
    m.save(output_html)

if __name__ == '__main__':
    if len(sys.argv) < 2:
        print("Usage: python map_generator.py <path_to_log_file>")
        sys.exit(1)

    input_log = sys.argv[1]
    generate_osm_map(input_log, 'index.html')
