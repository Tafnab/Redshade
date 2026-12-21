# Map data

The public domain geographic data in `world.inc` comes from [Natural Earth](https://www.naturalearthdata.com/about/terms-of-use/).

- [Countries at 1:110m](https://naturalearth.s3.amazonaws.com/110m_cultural/ne_110m_admin_0_countries.zip) supplies country outlines and ISO codes.
- [Time zones at 1:10m](https://naturalearth.s3.amazonaws.com/10m_cultural/ne_10m_time_zones.zip) supplies approximate bands and representative zone identifiers. Natural Earth credits International Mapping Associates.

The data uses longitude and latitude in hundredths of degrees. Shapes were simplified with Douglas–Peucker tolerances of 0.032 degrees for country borders and 0.16 degrees for time bands. Each ring records the feature number, code, first vertex and vertex count. Only the geographic data is compiled into the executable. The outlines are a visual aid and can be out of date. Select the desired time zone by name for scheduling.

The editor reads the system IANA zone table in `/usr/share/zoneinfo/zone.tab`. If present, the [GeoNames](https://www.geonames.org/) cities file at `/usr/share/libtimezonemap/ui/cities15000.txt` provides closer place names and zone suggestions. Debian distributes that text file in `libtimezonemap-data` with attribution to the GeoNames community under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). It is optional and is not bundled. No timezonemap library or header is needed.
