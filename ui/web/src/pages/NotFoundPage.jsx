import { Link } from 'react-router-dom';
import { useTitle } from '../hooks.js';

export function NotFoundPage({ message = 'This page does not exist.' }) {
  useTitle('Not found');
  return (
    <section className="state state-empty">
      <strong>Not found</strong>
      <p>{message}</p>
      <Link to="/" className="button">Go to the current season</Link>
    </section>
  );
}
