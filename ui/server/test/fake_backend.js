// A stand-in for football_api --stdio that speaks the same protocol (used by the bridge tests only).
import readline from 'node:readline';

const counters = {};
console.log(JSON.stringify({ event: 'ready', ok: true, matches: 3 }));
const rl = readline.createInterface({ input: process.stdin });
rl.on('line', (line) => {
  const fields = line.split('\t');
  const [command] = fields;
  counters[command] = (counters[command] ?? 0) + 1;
  switch (command) {
    case 'quit':
      process.exit(0);
      break;
    case 'slow':
      break; // never answers
    case 'crash':
      process.exit(3);
      break;
    case 'garbage':
      console.log('this is not json');
      break;
    case 'echo':
      console.log(JSON.stringify({ ok: true, result: { fields, count: counters.echo } }));
      break;
    case 'delay': {
      setTimeout(() => console.log(JSON.stringify({ ok: true, result: { fields } })), Number(fields[1] ?? 10));
      break;
    }
    case 'meta':
      console.log(JSON.stringify({ ok: true, result: { calls: counters.meta, current_season: 2026 } }));
      break;
    case 'reload':
      console.log(JSON.stringify({ ok: true, result: { reloaded: true } }));
      break;
    case 'team':
      if (fields[2] === 'Nobody FC') console.log(JSON.stringify({ ok: false, error: { code: 'unknown_team', message: 'No such team.' } }));
      else console.log(JSON.stringify({ ok: true, result: { fields } }));
      break;
    case 'match':
      console.log(JSON.stringify({ ok: false, error: { code: 'unknown_match', message: 'No such match.' } }));
      break;
    case 'dates':
      console.log(JSON.stringify({ ok: false, error: { code: 'no_data', message: 'No match data.' } }));
      break;
    case 'standings':
      console.log(JSON.stringify({ ok: false, error: { code: 'weird_new_code', message: 'x' } }));
      break;
    case 'fixtures':
      console.log(JSON.stringify({ ok: true, result: { fields } }));
      break;
    default:
      console.log(JSON.stringify({ ok: false, error: { code: 'bad_request', message: `Unknown command '${command}'.` } }));
  }
});
