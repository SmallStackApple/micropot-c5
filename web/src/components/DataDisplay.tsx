import { ArrowRight } from "lucide-react";

export function MetricCard({ label, value, detail, icon, tone = "default" }: {
  label: string;
  value: React.ReactNode;
  detail?: React.ReactNode;
  icon?: React.ReactNode;
  tone?: "default" | "warn" | "danger";
}) {
  return <article className={`metric-card metric-card--${tone} m-nolift`}>
    <div className="metric-card__label">{icon}<span>{label}</span></div>
    <div className="metric-card__value mono">{value}</div>
    {detail && <div className="metric-card__detail">{detail}</div>}
  </article>;
}

export function SectionHeading({ title, description, action }: { title: string; description?: string; action?: React.ReactNode }) {
  return <div className="section-heading">
    <div><h2>{title}</h2>{description && <p>{description}</p>}</div>
    {action}
  </div>;
}

export function TextLink({ children }: { children: React.ReactNode }) {
  return <span className="text-link-content">{children}<ArrowRight size={15} aria-hidden="true" /></span>;
}
