import type { Metadata } from "next";
import Link from "next/link";
import { ArrowRight, ShieldCheck } from "lucide-react";
import { copyright, productStatus } from "@/lib/content";

export const metadata: Metadata = {
  title: "Software terms",
  description:
    "Mozhi is proprietary closed-source software. All Rights Reserved. Read the ownership and distribution notice for the official website.",
};

export default function SoftwareTerms() {
  return (
    <div className="container release-page">
      <div className="page-heading">
        <span className="kicker">
          <span />
          SOFTWARE &amp; OWNERSHIP
        </span>
        <h1>
          Built with intention.
          <br />
          <span>All rights reserved.</span>
        </h1>
        <p>Mozhi is a Proprietary Closed-Source Programming Language.</p>
      </div>
      <article className="docs-article legal-article">
        <div className="callout">
          <ShieldCheck size={20} />
          <div>
            <strong>{productStatus}</strong>
            <p>{copyright}</p>
          </div>
        </div>
        <section className="doc-section">
          <h2>Ownership and availability</h2>
          <p>
            Mozhi’s implementation is proprietary and closed source. This
            website does not provide implementation internals for public
            browsing or unrestricted redistribution. The installation page
            provides a verified compiled interpreter from a previously published
            official release, governed by the terms supplied with that release.
            No permission to copy, modify or distribute proprietary software is
            granted by viewing this website.
          </p>
        </section>
        <section className="doc-section">
          <h2>Documentation and examples</h2>
          <p>
            Language guides, CLI commands, example programs, compiler and
            interpreter information, and MZX documentation remain available for
            learning about Mozhi. Their availability does not grant access to
            its implementation.
          </p>
          <p>
            Use of a distributed release is governed by the terms supplied with
            that release. This notice does not retroactively replace the terms
            accompanying previously distributed versions.
          </p>
        </section>
        <section className="doc-section">
          <h2>Third-party components</h2>
          <p>
            Third-party components retain their respective ownership, notices
            and applicable terms. Mozhi’s proprietary status does not override
            those obligations.
          </p>
        </section>
        <div className="doc-bottom">
          <span>{copyright}</span>
          <Link href="/docs/">
            Continue to the documentation
            <ArrowRight size={13} />
          </Link>
        </div>
      </article>
    </div>
  );
}
