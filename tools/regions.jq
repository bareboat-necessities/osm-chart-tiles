# Already running producers only. New plan artifacts include regions.json.
($coast[0].coverage | [ .[][1][] | . as [$y,$start,$end] |
    range($start;$end) | {key:([.,$y]|tostring),value:true} ] | from_entries) as $existing |
.jobs = ([.jobs[].cells[] | . + [if $existing[.[0]|tostring] then "" else "inland-" end]]
    | group_by([.[2],.[1]]) | map(
      sort_by([((.[0][0]/6)|floor),((.[0][1]/6)|floor),.[0]]) as $g |
      range(0;length;72) as $i | {
        key:($g[0][2]+($g[0][1]|join("+"))+"-"+("00"+(($i/72)|tostring))[-3:]),
        value:{inputs:$g[0][1],cells:($g[$i:$i+72]|map(.[:2]))}
      })|from_entries)
