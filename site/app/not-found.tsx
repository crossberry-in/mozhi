import Link from "next/link";
import { ArrowRight, FileQuestion } from "lucide-react";
export default function NotFound() {
  return (
    <div className="container not-found">
      <FileQuestion size={42} strokeWidth={1.2} />
      <span className="kicker">404 · A SMALL DETOUR</span>
      <h1>
        This page is still
        <br />
        an unwritten line.
      </h1>
      <p>Let’s get you back to something that exists.</p>
      <Link className="button button-green" href="/">
        Back to Mozhi
        <ArrowRight size={16} />
      </Link>
      <Link href="/docs/" className="text-link">
        Or explore the docs
      </Link>
    </div>
  );
}
