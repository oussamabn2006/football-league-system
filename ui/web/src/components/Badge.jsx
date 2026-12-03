import { hueFor, initials } from '../lib/format.js';

const TEAM_LOGOS = {
  afcbournemouth: 'afc-bournemouth',
  bournemouth: 'afc-bournemouth',
  arsenal: 'arsenal',
  astonvilla: 'aston-villa',
  birminghamcity: 'birmingham-city',
  blackburnrovers: 'blackburn-rovers',
  boltonwanderers: 'bolton-wanderers',
  brentford: 'brentford',
  brighton: 'brighton-and-hove-albion',
  brightonandhovealbion: 'brighton-and-hove-albion',
  burnley: 'burnley',
  cardiffcity: 'cardiff-city',
  charltonathletic: 'charlton-athletic',
  chelsea: 'chelsea',
  coventry: 'coventry-city',
  coventrycity: 'coventry-city',
  crystalpalace: 'crystal-palace',
  derbycounty: 'derby-county',
  everton: 'everton',
  fulham: 'fulham',
  hull: 'hull-city',
  hullcity: 'hull-city',
  ipswich: 'ipswich-town',
  ipswichtown: 'ipswich-town',
  leicester: 'leicester',
  leicestercity: 'leicester',
  leeds: 'leeds-united',
  leedsunited: 'leeds-united',
  liverpool: 'liverpool-fc',
  liverpoolfc: 'liverpool-fc',
  mancity: 'manchester-city',
  manchestercity: 'manchester-city',
  manchester: 'manchester-united',
  manchesterunited: 'manchester-united',
  manchesterutd: 'manchester-united',
  manutd: 'manchester-united',
  middlesbrough: 'middlesbrough',
  newcastle: 'newcastle-united',
  newcastleunited: 'newcastle-united',
  forest: 'nottingham-forest',
  nottinghamforest: 'nottingham-forest',
  norwich: 'norwich-city',
  norwichcity: 'norwich-city',
  portsmouth: 'portsmouth',
  queensparkrangers: 'queens-park-rangers',
  qpr: 'queens-park-rangers',
  sheffieldunited: 'sheffield-united',
  southampton: 'southampton',
  stokecity: 'stoke-city',
  swansea: 'swansea-city',
  swanseacity: 'swansea-city',
  sunderland: 'sunderland',
  spurs: 'tottenham-hotspur',
  tottenham: 'tottenham-hotspur',
  tottenhamhotspur: 'tottenham-hotspur',
  watford: 'watford',
  westbrom: 'west-bromwich-albion',
  westbromwichalbion: 'west-bromwich-albion',
  westham: 'west-ham-united',
  westhamunited: 'west-ham-united',
  wolverhamptonwanderers: 'wolverhampton-wanderers',
  wolves: 'wolverhampton-wanderers',
};

function logoFor(name) {
  const key = String(name ?? '').toLowerCase().replace(/&/g, 'and').replace(/[^a-z0-9]/g, '');
  return TEAM_LOGOS[key];
}

/** Uses the supplied club crest when available; names without an asset get an initials badge. */
export function Crest({ name, size = 'md' }) {
  const hue = hueFor(name);
  const logo = logoFor(name);
  return (
    <span
      className={`crest crest-${size}${logo ? ' crest-has-logo' : ''}`}
      style={logo ? undefined : { background: `hsl(${hue} 45% 28%)`, color: `hsl(${hue} 80% 88%)`, borderColor: `hsl(${hue} 45% 40%)` }}
      aria-hidden="true"
    >
      {logo ? <img className="crest-image" src={`/logos/${logo}-logo-footylogos.png`} alt="" loading="lazy" decoding="async" /> : initials(name)}
    </span>
  );
}

export function StatusBadge({ label, tone }) {
  return <span className={`badge badge-${tone}`}>{label}</span>;
}
