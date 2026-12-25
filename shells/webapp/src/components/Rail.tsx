import React from 'react';

interface RailItem {
  label: string;
  active?: boolean;
  icon: React.ReactNode;
}

const navItems: Omit<RailItem, 'active'>[] = [
  {
    label: 'Analyze',
    icon: (
      <svg width="21" height="21" viewBox="0 0 21 21" fill="none">
        <rect x="2" y="2" width="9" height="11" rx="1.4" stroke="currentColor" strokeWidth="1.6" />
        <rect x="12.5" y="2" width="6.5" height="6" rx="1.4" stroke="currentColor" strokeWidth="1.6" />
        <rect x="12.5" y="9.5" width="6.5" height="9.5" rx="1.4" stroke="currentColor" strokeWidth="1.6" />
        <rect x="2" y="14.5" width="9" height="4.5" rx="1.4" stroke="currentColor" strokeWidth="1.6" />
      </svg>
    ),
  },
  {
    label: 'History',
    icon: (
      <svg width="21" height="21" viewBox="0 0 21 21" fill="none">
        <rect x="3" y="3" width="15" height="3.6" rx="1.6" stroke="currentColor" strokeWidth="1.6" />
        <rect x="3" y="8.7" width="15" height="3.6" rx="1.6" stroke="currentColor" strokeWidth="1.6" />
        <rect x="3" y="14.4" width="15" height="3.6" rx="1.6" stroke="currentColor" strokeWidth="1.6" />
      </svg>
    ),
  },
  {
    label: 'Backup',
    icon: (
      <svg width="21" height="21" viewBox="0 0 21 21" fill="none">
        <rect x="2.5" y="4.5" width="16" height="13" rx="2" stroke="currentColor" strokeWidth="1.6" />
        <path d="M2.5 8.5H18.5" stroke="currentColor" strokeWidth="1.6" />
        <circle cx="10.5" cy="13" r="2.4" stroke="currentColor" strokeWidth="1.6" />
      </svg>
    ),
  },
  {
    label: 'Sync',
    icon: (
      <svg width="21" height="21" viewBox="0 0 21 21" fill="none">
        <path d="M4 8a7 7 0 0 1 12-2" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" />
        <path d="M17 13a7 7 0 0 1-12 2" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" />
        <path d="M16 2.5V6h-3.5" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" strokeLinejoin="round" />
        <path d="M5 18.5V15h3.5" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" strokeLinejoin="round" />
      </svg>
    ),
  },
];

const tuneIcon = (
  <svg width="21" height="21" viewBox="0 0 21 21" fill="none">
    <path d="M3 6h15M3 10.5h15M3 15h15" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" />
    <circle cx="7" cy="6" r="2.2" fill="var(--bg2)" stroke="currentColor" strokeWidth="1.6" />
    <circle cx="14" cy="10.5" r="2.2" fill="var(--bg2)" stroke="currentColor" strokeWidth="1.6" />
    <circle cx="8.5" cy="15" r="2.2" fill="var(--bg2)" stroke="currentColor" strokeWidth="1.6" />
  </svg>
);

const itemStyle = (active: boolean): React.CSSProperties => ({
  width: 54,
  display: 'flex',
  flexDirection: 'column',
  alignItems: 'center',
  gap: 5,
  padding: '9px 0',
  borderRadius: 12,
  fontSize: 9.5,
  fontWeight: 600,
  cursor: 'pointer',
  color: active ? 'var(--ac)' : 'var(--tx-dim)',
  background: active ? 'rgba(var(--ac-rgb),0.12)' : 'transparent',
});

// Only Analyze exists so far; the others are shown but cannot be chosen.
const soonProps = {
  'aria-disabled': true,
  title: 'Coming soon',
  style: { ...itemStyle(false), cursor: 'default', opacity: 0.4 },
};

const Rail: React.FC = () => {
  return (
    <div style={{
      width: 68,
      flexShrink: 0,
      display: 'flex',
      flexDirection: 'column',
      alignItems: 'center',
      gap: 5,
      padding: '12px 0',
      background: 'var(--bg2)',
      borderRight: '1px solid var(--bd)',
    }}>
      {navItems.map((item) => (
        <div key={item.label} {...(item.label === 'Analyze' ? { style: itemStyle(true) } : soonProps)}>
          {item.icon}
          <span>{item.label}</span>
        </div>
      ))}

      <div style={{ flex: 1 }} />

      <div {...soonProps}>
        {tuneIcon}
        <span>Tune</span>
      </div>
    </div>
  );
};

export default Rail;
