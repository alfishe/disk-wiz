import { getAgeGroupRank, getSizeBucketRank } from './paths';
import { ACTIVITY_META, TYPE_GROUPS } from './theme';

// For the demo data; the engine gives a search with each row, next to its limits.
const AGES = ['age<=1d', 'age>1d age<=7d', 'age>7d age<=30d', 'age>30d age<=365d', 'age>365d'];
const SIZES = ['>=1gb', '>=100m <1gb', '>=10m <100m', '>=1m <10m', '<1m'];

/** An extension can hold a space or a "|", which would end the word of a query: any character stands for it. */
const extensionQuery = (label: string) => `*${label.replace(/[\s|]/g, '?')}`;

/** The search for the files that a row of a panel counts. `lens` is a category, by its label. `given`: that of the engine. */
export function insightSearch(cardTitle: string, label: string, given?: string): { query: string; lens: string | null } {
  const card = cardTitle.toLowerCase();
  let q = '';
  let lens: string | null = null;

  if (card.includes('category')) {
    lens = label;
  } else if (given) {
    q = given;
  } else if (card.includes('extension')) {
    q = extensionQuery(label);
  } else if (card.includes('type')) {
    const group = TYPE_GROUPS.find((g: any) => g.label.toLowerCase() === label.toLowerCase() || g.key === label.toLowerCase());
    if (group) {
      q = group.exts.map((ext: string) => `*.${ext}`).join('|');
    } else {
      q = `*${label}`;
    }
  } else if (card.includes('activity')) {
    const clean = label.toLowerCase().trim();
    const actKey = Object.keys(ACTIVITY_META).find(k => ACTIVITY_META[k].label.toLowerCase() === clean) || '';
    if (actKey === 'dev') q = 'node_modules|docker|Xcode.app|/Code';
    else if (actKey === 'game') q = 'Steam|Epic|/Games';
    else if (actKey === 'art') q = 'Creative Suite|/Pictures|/Movies';
    else if (actKey === 'prod') q = '/Documents|/Downloads';
    else if (actKey === 'sys') q = '/Library/Caches|/System|/Library|/Applications';
  } else if (card.includes('size')) {
    q = SIZES[getSizeBucketRank(label)] ?? '';
  } else if (card.includes('age')) {
    q = AGES[getAgeGroupRank(label)] ?? '';
  } else if (card.includes('software') || card.includes('source')) {
    const clean = label.toLowerCase().trim();
    if (clean.includes('node')) q = 'node_modules';
    else if (clean.includes('docker')) q = 'docker';
    else if (clean.includes('xcode')) q = 'Xcode.app';
    else if (clean.includes('creative') || clean.includes('adobe')) q = 'Creative Suite|Adobe';
    else if (clean.includes('games') || clean.includes('steam')) q = 'Games|Steam|Epic';
    else if (clean.includes('photo') || clean.includes('pictures')) q = 'Pictures|Photo';
    else if (clean.includes('video') || clean.includes('movies')) q = 'Movies|Video';
    else if (clean.includes('code')) q = 'Code';
    else if (clean.includes('downloads')) q = 'Downloads';
    else if (clean.includes('documents')) q = 'Documents';
    else if (clean.includes('caches') || clean.includes('temp')) q = 'Caches|Temp';
    else if (clean.includes('system') || clean.includes('library')) q = 'System|Library';
    else if (clean.includes('applications')) q = 'Applications';
    else q = label;
  } else if (card.includes('reclaim')) {
    if (label.toLowerCase().includes('node_modules')) {
      q = 'node_modules';
    } else if (label.toLowerCase().includes('installer')) {
      q = '*.dmg|*.iso|*.pkg|*.msi';
    } else if (label.toLowerCase().includes('cache')) {
      q = '*.cache|*.tmp|*.log';
    } else if (label.toLowerCase().includes('old & large')) {
      q = 'age>=365d >=100m';
    } else {
      q = 'age>=365d';
    }
  } else if (card.includes('user')) {
    const clean = label.toLowerCase().trim();
    if (clean.includes('alex')) q = 'alex';
    else if (clean.includes('maria')) q = 'maria';
    else if (clean.includes('shared')) q = 'Shared';
    else if (clean.includes('guest')) q = 'guest';
    else q = label;
  }

  return { query: q, lens };
}
